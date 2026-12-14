#!/usr/bin/env python3
"""End-to-end tests for Google OAuth 2.0, YouTube Data API v3, handoff, and MPRIS.

Runs completely offline using local loopback mock HTTP servers for Google OAuth
and YouTube Data API v3, plus a mock opener script and mock playerctl binary.
"""

from __future__ import annotations

import json
import os
import pty
import select
import signal
import stat
import subprocess
import sys
import tempfile
import termios
import threading
import time
import urllib.parse
import urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

HYBRID_DIR = Path(__file__).resolve().parent.parent
if str(HYBRID_DIR) not in sys.path:
    sys.path.insert(0, str(HYBRID_DIR))

from providers import YouTubeMusicProvider, create_provider  # noqa: E402
from providers.google_auth import GoogleAuthManager, load_client_config  # noqa: E402
from providers.mpris import validate_handoff_url  # noqa: E402
from providers.youtube_music import (  # noqa: E402
    clean_artist_name,
    parse_iso8601_duration,
)


def _loopback_env(base: dict[str, str] | None = None) -> dict[str, str]:
    env = dict(os.environ if base is None else base)
    for key in (
        "SONIT_PROVIDER",
        "SONIT_SUBSONIC_URL",
        "SONIT_NAVIDROME_URL",
        "SONIT_JELLYFIN_URL",
        "SONIT_LIBRARY",
        "SONIT_GOOGLE_TOKENS",
        "SONIT_GOOGLE_CLIENT_ID",
        "SONIT_GOOGLE_CLIENT_SECRET",
        "SONIT_GOOGLE_CLIENT_SECRETS",
    ):
        env.pop(key, None)
    existing = env.get("NO_PROXY") or env.get("no_proxy") or ""
    bypass = "127.0.0.1,localhost"
    merged = f"{existing},{bypass}" if existing else bypass
    env["NO_PROXY"] = merged
    env["no_proxy"] = merged
    return env


class MockGoogleYouTubeServer:
    """Mock Google OAuth 2.0 + Userinfo + YouTube Data API v3 server."""

    def __init__(self) -> None:
        self.expected_token = "ya29.initial-token"
        self.refreshed_token = "ya29.refreshed-token"
        self.refresh_calls = 0
        self.auth_codes_seen: list[str] = []

        parent = self

        class Handler(BaseHTTPRequestHandler):
            def log_message(self, format: str, *args: object) -> None:
                return

            def _send_json(self, status: int, payload: object) -> None:
                body = json.dumps(payload).encode("utf-8")
                self.send_response(status)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

            def do_POST(self) -> None:
                if self.path != "/token":
                    self.send_response(404)
                    self.end_headers()
                    return
                length = int(self.headers.get("Content-Length", "0"))
                raw = self.rfile.read(length).decode("utf-8")
                form = urllib.parse.parse_qs(raw, keep_blank_values=True)
                grant = (form.get("grant_type") or [""])[0]

                if grant == "authorization_code":
                    code = (form.get("code") or [""])[0]
                    verifier = (form.get("code_verifier") or [""])[0]
                    if not code or not verifier:
                        self._send_json(400, {"error": "invalid_request"})
                        return
                    parent.auth_codes_seen.append(code)
                    self._send_json(
                        200,
                        {
                            "access_token": parent.expected_token,
                            "refresh_token": "1//mock-refresh-token",
                            "expires_in": 3600,
                            "token_type": "Bearer",
                            "scope": "https://www.googleapis.com/auth/youtube.readonly",
                        },
                    )
                elif grant == "refresh_token":
                    parent.refresh_calls += 1
                    self._send_json(
                        200,
                        {
                            "access_token": parent.refreshed_token,
                            "expires_in": 3600,
                            "token_type": "Bearer",
                        },
                    )
                else:
                    self._send_json(400, {"error": "unsupported_grant_type"})

            def do_GET(self) -> None:
                parsed = urllib.parse.urlsplit(self.path)
                params = urllib.parse.parse_qs(parsed.query, keep_blank_values=True)
                auth = self.headers.get("Authorization", "")
                valid_tokens = {
                    f"Bearer {parent.expected_token}",
                    f"Bearer {parent.refreshed_token}",
                }
                if auth not in valid_tokens:
                    self._send_json(
                        401, {"error": {"message": "Invalid Credentials"}}
                    )
                    return

                if parsed.path == "/userinfo":
                    self._send_json(
                        200,
                        {"email": "listener@gmail.com", "name": "SONIT Listener"},
                    )
                elif parsed.path == "/youtube/v3/channels":
                    self._send_json(
                        200,
                        {
                            "items": [
                                {"id": "UC123", "snippet": {"title": "My Music Channel"}}
                            ]
                        },
                    )
                elif parsed.path == "/youtube/v3/videos":
                    if (params.get("myRating") or [""])[0] != "like":
                        self._send_json(400, {"error": {"message": "expected myRating=like"}})
                        return
                    self._send_json(
                        200,
                        {
                            "items": [
                                {
                                    "id": "dQw4w9WgXcQ",
                                    "snippet": {
                                        "title": "Midnight Synth",
                                        "channelTitle": "Wave Runner - Topic",
                                    },
                                    "contentDetails": {"duration": "PT3M42S"},
                                },
                                {
                                    "id": "abc123XYZ90",
                                    "snippet": {
                                        "title": "Neon Horizon",
                                        "channelTitle": "Solar Echo - Topic",
                                    },
                                    "contentDetails": {"duration": "PT4M15S"},
                                },
                            ]
                        },
                    )
                elif parsed.path == "/youtube/v3/playlists":
                    self._send_json(
                        200,
                        {
                            "items": [
                                {
                                    "id": "PLfocus001",
                                    "snippet": {"title": "Coding Focus"},
                                    "contentDetails": {"itemCount": 2},
                                }
                            ]
                        },
                    )
                elif parsed.path == "/youtube/v3/playlistItems":
                    self._send_json(
                        200,
                        {
                            "items": [
                                {
                                    "snippet": {
                                        "title": "Deep Space Flow",
                                        "videoOwnerChannelTitle": "Orbital - Topic",
                                        "resourceId": {"videoId": "plTrack0001"},
                                    }
                                }
                            ]
                        },
                    )
                elif parsed.path == "/youtube/v3/search":
                    q = (params.get("q") or [""])[0]
                    self._send_json(
                        200,
                        {
                            "items": [
                                {
                                    "id": {"videoId": "srchTrack01"},
                                    "snippet": {
                                        "title": f"Match for {q}",
                                        "channelTitle": "Search Band - Topic",
                                    },
                                }
                            ]
                        },
                    )
                else:
                    self.send_response(404)
                    self.end_headers()

        self._server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self._thread = threading.Thread(target=self._server.serve_forever, daemon=True)

    @property
    def base_url(self) -> str:
        host, port = self._server.server_address
        return f"http://{host}:{port}"

    def __enter__(self) -> MockGoogleYouTubeServer:
        self._thread.start()
        return self

    def __exit__(self, *_exc: object) -> None:
        self._server.shutdown()
        self._server.server_close()


def test_helpers() -> None:
    assert parse_iso8601_duration("PT3M42S") == 222
    assert parse_iso8601_duration("PT1H2M5S") == 3725
    assert parse_iso8601_duration("PT45S") == 45
    assert parse_iso8601_duration("invalid") == 0

    assert clean_artist_name("Wave Runner - Topic") == "Wave Runner"
    assert clean_artist_name("Regular Artist") == "Regular Artist"

    assert (
        validate_handoff_url("https://music.youtube.com/watch?v=dQw4w9WgXcQ")
        == "https://music.youtube.com/watch?v=dQw4w9WgXcQ"
    )
    for bad in ("http://music.youtube.com/watch?v=x", "https://evil.example/watch?v=x", "file:///etc/passwd"):
        try:
            validate_handoff_url(bad)
        except ValueError:
            pass
        else:
            raise AssertionError(f"expected ValueError for {bad!r}")


def test_oauth_pkce_and_refresh(server: MockGoogleYouTubeServer, tmp: Path) -> Path:
    token_path = tmp / "google_tokens.json"
    env = _loopback_env()
    env["SONIT_GOOGLE_CLIENT_ID"] = "mock-client-id.apps.googleusercontent.com"
    env["SONIT_GOOGLE_CLIENT_SECRET"] = "mock-client-secret"
    env["SONIT_GOOGLE_TOKENS"] = str(token_path)
    env["SONIT_GOOGLE_AUTH_URL"] = f"{server.base_url}/auth"
    env["SONIT_GOOGLE_TOKEN_URL"] = f"{server.base_url}/token"
    env["SONIT_GOOGLE_USERINFO_URL"] = f"{server.base_url}/userinfo"

    manager = GoogleAuthManager(env=env, token_path=token_path)

    def simulate_browser(authorize_url: str) -> None:
        parsed = urllib.parse.urlsplit(authorize_url)
        params = urllib.parse.parse_qs(parsed.query)
        redirect_uri = params["redirect_uri"][0]
        state = params["state"][0]
        assert params["code_challenge_method"][0] == "S256"
        assert "youtube.readonly" in params["scope"][0]

        def _hit_callback() -> None:
            cb_url = f"{redirect_uri}?code=auth-code-99&state={urllib.parse.quote(state)}"
            opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
            with opener.open(cb_url, timeout=5) as resp:
                assert resp.status == 200

        threading.Thread(target=_hit_callback, daemon=True).start()

    # Temporarily bypass proxy in-process for urllib to loopback mock server.
    old_no_proxy = os.environ.get("NO_PROXY")
    os.environ["NO_PROXY"] = "127.0.0.1,localhost"
    try:
        result = manager.login_interactive(
            open_browser=False,
            timeout_seconds=10.0,
            on_auth_url=simulate_browser,
        )
        assert result["authenticated"] is True
        assert result["email"] == "listener@gmail.com"
        assert server.auth_codes_seen == ["auth-code-99"]

        mode = stat.S_IMODE(token_path.stat().st_mode)
        assert mode == 0o600, f"expected 0600 permissions, got {oct(mode)}"

        # Force token expiry and verify auto-refresh persists fresh token.
        stored = json.loads(token_path.read_text(encoding="utf-8"))
        stored["expires_at"] = time.time() - 10
        token_path.write_text(json.dumps(stored), encoding="utf-8")

        refreshed_manager = GoogleAuthManager(env=env, token_path=token_path)
        new_token = refreshed_manager.get_access_token()
        assert new_token == server.refreshed_token
        assert server.refresh_calls == 1
        assert stat.S_IMODE(token_path.stat().st_mode) == 0o600
    finally:
        if old_no_proxy is None:
            os.environ.pop("NO_PROXY", None)
        else:
            os.environ["NO_PROXY"] = old_no_proxy

    return token_path


def run_sidecar_commands(
    python: str, backend: str, env: dict[str, str], commands: list[dict]
) -> list[dict]:
    payload = "\n".join(json.dumps(cmd) for cmd in commands) + "\n"
    proc = subprocess.run(
        [python, backend],
        input=payload,
        capture_output=True,
        text=True,
        env=env,
        timeout=15,
    )
    assert proc.returncode == 0, f"backend failed: {proc.stderr}"
    replies = [json.loads(line) for line in proc.stdout.splitlines() if line.strip()]
    replies.sort(key=lambda item: item.get("request_id", 0))
    return replies


def read_until(master: int, needles: list[bytes], timeout: float = 10.0) -> bytes:
    data = b""
    deadline = time.monotonic() + timeout
    while not all(needle in data for needle in needles):
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise AssertionError(
                f"timed out waiting for {needles!r}; last output: {data[-500:]!r}"
            )
        readable = select.select([master], [], [], remaining)[0]
        if not readable:
            continue
        chunk = os.read(master, 65536)
        if not chunk:
            break
        data += chunk
    return data


def make_mock_tools(tmp: Path) -> tuple[Path, Path, Path, Path]:
    bin_dir = tmp / "bin"
    bin_dir.mkdir()
    opened_log = tmp / "opened_urls.txt"
    mpris_log = tmp / "mpris_actions.txt"

    opener_script = bin_dir / "mock-open"
    opener_script.write_text(
        f"#!/bin/sh\necho \"$1\" >> '{opened_log}'\n", encoding="utf-8"
    )
    opener_script.chmod(0o755)

    playerctl_script = bin_dir / "playerctl"
    playerctl_script.write_text(
        f"""#!/bin/sh
if [ "$1" = "--list-all" ]; then
    echo "chromium.instance1234"
    exit 0
fi
if [ "$1" = "--player" ]; then
    shift 2
fi
if [ "$1" = "metadata" ]; then
    printf "Playing\\tMidnight Synth\\tWave Runner\\t45000000\\t222000000\\n"
    exit 0
fi
echo "$1" >> '{mpris_log}'
exit 0
""",
        encoding="utf-8",
    )
    playerctl_script.chmod(0o755)
    return bin_dir, opener_script, opened_log, mpris_log


def test_system_client_config_discovery(tmp: Path) -> None:
    user_cfg = tmp / "user_cfg"
    etc_dir = tmp / "etc_sonit"
    share_dir = tmp / "share_sonit"
    etc_dir.mkdir()
    share_dir.mkdir()

    (share_dir / "google_client_secret.json").write_text(
        json.dumps({"installed": {"client_id": "share-id", "client_secret": "share-sec"}}),
        encoding="utf-8",
    )
    env = {
        "XDG_CONFIG_HOME": str(user_cfg),
        "SONIT_SYSTEM_CONFIG_DIRS": f"{etc_dir}:{share_dir}",
    }
    assert load_client_config(env) == ("share-id", "share-sec")

    (etc_dir / "google_client_secret.json").write_text(
        json.dumps({"installed": {"client_id": "etc-id", "client_secret": "etc-sec"}}),
        encoding="utf-8",
    )
    assert load_client_config(env) == ("etc-id", "etc-sec")

    user_sonit = user_cfg / "sonit"
    user_sonit.mkdir(parents=True)
    (user_sonit / "google_client_secret.json").write_text(
        json.dumps({"installed": {"client_id": "user-id", "client_secret": "user-sec"}}),
        encoding="utf-8",
    )
    assert load_client_config(env) == ("user-id", "user-sec")


def test_in_tui_google_login_logout(
    server: MockGoogleYouTubeServer,
    tmp: Path,
    backend: str,
    python: str,
    ui_bin: str,
) -> None:
    empty_lib = tmp / "empty_lib"
    empty_lib.mkdir()
    token_path = tmp / "in_tui_tokens.json"
    share_dir = tmp / "pkg_share"
    share_dir.mkdir()
    (share_dir / "google_client_secret.json").write_text(
        json.dumps(
            {
                "installed": {
                    "client_id": "archtitan-pkg-client-id",
                    "client_secret": "archtitan-pkg-secret",
                }
            }
        ),
        encoding="utf-8",
    )

    # Mock browser script that completes the loopback OAuth callback.
    mock_browser = tmp / "mock_oauth_browser.py"
    mock_browser.write_text(
        """#!/usr/bin/env python3
import sys, urllib.parse, urllib.request
parsed = urllib.parse.urlsplit(sys.argv[1])
params = urllib.parse.parse_qs(parsed.query)
cb = f"{params['redirect_uri'][0]}?code=tui-auth-code&state={urllib.parse.quote(params['state'][0])}"
opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
with opener.open(cb, timeout=5) as resp:
    assert resp.status == 200
""",
        encoding="utf-8",
    )
    mock_browser.chmod(0o755)

    env = _loopback_env()
    env["SONIT_LIBRARY"] = str(empty_lib)
    env["SONIT_GOOGLE_TOKENS"] = str(token_path)
    env["SONIT_SYSTEM_CONFIG_DIRS"] = str(share_dir)
    env["SONIT_GOOGLE_AUTH_URL"] = f"{server.base_url}/auth"
    env["SONIT_GOOGLE_TOKEN_URL"] = f"{server.base_url}/token"
    env["SONIT_GOOGLE_USERINFO_URL"] = f"{server.base_url}/userinfo"
    env["SONIT_YOUTUBE_API_BASE"] = f"{server.base_url}/youtube/v3"
    env["SONIT_OAUTH_OPEN_CMD"] = f"{python} {mock_browser}"
    env["TERM"] = "xterm-256color"
    env["NO_COLOR"] = ""

    # Start in Local mode (token file does not exist yet).
    assert not token_path.exists()
    master, slave = pty.openpty()
    termios.tcsetwinsize(slave, (30, 110))
    proc = subprocess.Popen(
        [ui_bin, backend, "--python", python, "--ao", "null"],
        stdin=slave,
        stdout=slave,
        stderr=subprocess.PIPE,
        env=env,
    )
    os.close(slave)
    try:
        read_until(master, [b"SONIT", b"[Local]"])
        os.write(master, b"g")  # sign in with Google in-app!
        read_until(master, [b"listener@gmail.com", b"Midnight Synth"])
        assert token_path.is_file()
        assert stat.S_IMODE(token_path.stat().st_mode) == 0o600
        os.write(master, b"G")  # sign out of Google in-app!
        read_until(master, [b"[Local]"])
        assert not token_path.exists()
        os.write(master, b"q")
        deadline = time.monotonic() + 10
        while proc.poll() is None and time.monotonic() < deadline:
            if select.select([master], [], [], 0.1)[0]:
                try:
                    if not os.read(master, 65536):
                        break
                except OSError:
                    break
        proc.wait(timeout=5)
    except Exception:
        proc.send_signal(signal.SIGKILL)
        proc.wait(timeout=5)
        raise
    finally:
        os.close(master)

    stderr = proc.stderr.read().decode(errors="replace")
    assert proc.returncode == 0, stderr


def main() -> int:
    if len(sys.argv) not in {3, 4}:
        print("usage: youtube_music_smoke.py BACKEND PYTHON [UI_BIN]", file=sys.stderr)
        return 2

    backend, python = sys.argv[1:3]
    ui_bin = sys.argv[3] if len(sys.argv) == 4 else None

    test_helpers()
    print("[ok] youtube music helpers")

    with tempfile.TemporaryDirectory(prefix="sonit-ytm-") as tmp_dir:
        tmp = Path(tmp_dir)
        test_system_client_config_discovery(tmp)
        print("[ok] system-wide OS client config discovery (/etc & /usr/share)")
        with MockGoogleYouTubeServer() as server:
            token_path = test_oauth_pkce_and_refresh(server, tmp)
            print("[ok] google oauth2 pkce + 0600 token store + auto-refresh")

            bin_dir, opener_script, opened_log, mpris_log = make_mock_tools(tmp)

            env = _loopback_env()
            env["SONIT_GOOGLE_TOKENS"] = str(token_path)
            env["SONIT_YOUTUBE_API_BASE"] = f"{server.base_url}/youtube/v3"
            env["SONIT_GOOGLE_TOKEN_URL"] = f"{server.base_url}/token"
            env["SONIT_OPEN_CMD"] = str(opener_script)
            env["PATH"] = f"{bin_dir}:{env.get('PATH', '')}"

            assert isinstance(create_provider(env), YouTubeMusicProvider)

            # Sidecar commands: ping, default liked search, explicit search, playlists,
            # playlist_tracks, resolve, handoff, mpris_status, mpris_control.
            replies = run_sidecar_commands(
                python,
                backend,
                env,
                [
                    {"request_id": 1, "cmd": "ping"},
                    {"request_id": 2, "cmd": "search", "query": ""},
                    {"request_id": 3, "cmd": "search", "query": "synthwave"},
                    {"request_id": 4, "cmd": "playlists"},
                    {"request_id": 5, "cmd": "playlist_tracks", "id": "PLfocus001"},
                    {"request_id": 6, "cmd": "resolve", "id": "dQw4w9WgXcQ"},
                    {"request_id": 7, "cmd": "handoff", "id": "dQw4w9WgXcQ"},
                    {"request_id": 8, "cmd": "mpris_status"},
                    {"request_id": 9, "cmd": "mpris_control", "action": "play_pause"},
                    {"request_id": 10, "cmd": "shutdown"},
                ],
            )
            assert replies[0]["ok"] and replies[0]["result"]["provider"] == "youtube_music"
            assert replies[0]["result"]["playback_mode"] == "handoff_mpris"
            assert replies[0]["result"]["account"] == "listener@gmail.com"
            assert replies[1]["ok"] and replies[1]["result"][0]["title"] == "Midnight Synth"
            assert replies[1]["result"][0]["artist"] == "Wave Runner"
            assert replies[1]["result"][0]["duration"] == 222
            assert replies[2]["ok"] and "Match for synthwave" in replies[2]["result"][0]["title"]
            assert replies[3]["ok"] and replies[3]["result"][0]["id"] == "LL"
            assert replies[3]["result"][1]["name"] == "Coding Focus"
            assert replies[4]["ok"] and replies[4]["result"][0]["title"] == "Deep Space Flow"
            assert replies[5]["ok"] and replies[5]["result"]["mode"] == "handoff"
            assert replies[5]["result"]["url"] == "https://music.youtube.com/watch?v=dQw4w9WgXcQ"
            assert replies[6]["ok"] and replies[6]["result"]["opened"] is True
            assert replies[7]["ok"] and replies[7]["result"]["status"] == "Playing"
            assert replies[8]["ok"] and replies[8]["result"]["action"] == "play_pause"

            # Wait briefly for detached opener script to flush.
            deadline = time.monotonic() + 3.0
            while not opened_log.exists() and time.monotonic() < deadline:
                time.sleep(0.05)
            assert "https://music.youtube.com/watch?v=dQw4w9WgXcQ" in opened_log.read_text(encoding="utf-8")
            assert "play-pause" in mpris_log.read_text(encoding="utf-8")
            print("[ok] youtube data api v3 + official handoff + mpris sidecar")

            # Drive real hybrid-ui binary in YouTube Music companion mode over PTY.
            if ui_bin:
                opened_log.unlink(missing_ok=True)
                mpris_log.unlink(missing_ok=True)

                ui_env = dict(env)
                ui_env["TERM"] = "xterm-256color"
                ui_env["NO_COLOR"] = ""

                master, slave = pty.openpty()
                termios.tcsetwinsize(slave, (30, 110))
                proc = subprocess.Popen(
                    [ui_bin, backend, "--python", python, "--ao", "null"],
                    stdin=slave,
                    stdout=slave,
                    stderr=subprocess.PIPE,
                    env=ui_env,
                )
                os.close(slave)
                try:
                    read_until(master, [b"SONIT", b"listener@gmail.com", b"Midnight Synth"])
                    os.write(master, b"\r")  # handoff first liked song to YT Music
                    read_until(master, [b"Playing", b"chromium.instance1234"])
                    os.write(master, b" ")  # MPRIS play-pause
                    os.write(master, b"p")  # load playlists
                    read_until(master, [b"Coding Focus"])
                    os.write(master, b"q")
                    deadline = time.monotonic() + 10
                    while proc.poll() is None and time.monotonic() < deadline:
                        if select.select([master], [], [], 0.1)[0]:
                            try:
                                if not os.read(master, 65536):
                                    break
                            except OSError:
                                break
                    proc.wait(timeout=5)
                except Exception:
                    proc.send_signal(signal.SIGKILL)
                    proc.wait(timeout=5)
                    raise
                finally:
                    os.close(master)

                stderr = proc.stderr.read().decode(errors="replace")
                assert proc.returncode == 0, stderr
                assert "https://music.youtube.com/watch?v=dQw4w9WgXcQ" in opened_log.read_text(encoding="utf-8")
                assert "play-pause" in mpris_log.read_text(encoding="utf-8")
                print("[ok] hybrid-ui youtube music companion + mpris pty")

                test_in_tui_google_login_logout(server, tmp, backend, python, ui_bin)
                print("[ok] hybrid-ui in-app google login (g) and logout (G)")

    return 0


if __name__ == "__main__":
    raise SystemExit(main())

