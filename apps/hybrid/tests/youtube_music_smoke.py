#!/usr/bin/env python3
"""End-to-end tests for native C++ Google OAuth 2.0, YouTube Data API v3, handoff, and MPRIS.

Runs completely offline using local loopback mock HTTP servers for Google OAuth
and YouTube Data API v3, plus mock browser/opener/playerctl scripts. Invokes
only the compiled native C++ binaries (hybrid-smoke and hybrid-ui).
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
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path


def _loopback_env() -> dict[str, str]:
    env = dict(os.environ)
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
                    self._send_json(401, {"error": {"message": "Invalid Credentials"}})
                    return

                if parsed.path == "/userinfo":
                    self._send_json(
                        200,
                        {"email": "listener@gmail.com", "name": "SONIT Listener"},
                    )
                elif parsed.path == "/youtube/v3/channels":
                    self._send_json(
                        200,
                        {"items": [{"id": "UC123", "snippet": {"title": "My Music Channel"}}]},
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


def run_json(binary: str, args: list[str], env: dict[str, str]) -> object:
    proc = subprocess.run(
        [binary, *args], capture_output=True, text=True, env=env, timeout=20
    )
    assert proc.returncode == 0, f"{args}: {proc.stderr}"
    return json.loads(proc.stdout)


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


def make_mock_tools(tmp: Path) -> tuple[Path, Path, Path, Path, Path]:
    bin_dir = tmp / "bin"
    bin_dir.mkdir()
    opened_log = tmp / "opened_urls.txt"
    mpris_log = tmp / "mpris_actions.txt"

    opener_script = bin_dir / "mock-open"
    opener_script.write_text(
        f"#!/bin/sh\necho \"$1\" >> '{opened_log}'\n", encoding="utf-8"
    )
    opener_script.chmod(0o755)

    oauth_browser = bin_dir / "mock-oauth-browser"
    oauth_browser.write_text(
        f"""#!{sys.executable}
import sys, urllib.parse, urllib.request
parsed = urllib.parse.urlsplit(sys.argv[1])
params = urllib.parse.parse_qs(parsed.query)
assert params["code_challenge_method"][0] == "S256"
assert "youtube.readonly" in params["scope"][0]
cb = f"{{params['redirect_uri'][0]}}?code=native-auth-code&state={{urllib.parse.quote(params['state'][0])}}"
opener = urllib.request.build_opener(urllib.request.ProxyHandler({{}}))
with opener.open(cb, timeout=5) as resp:
    assert resp.status == 200
""",
        encoding="utf-8",
    )
    oauth_browser.chmod(0o755)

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
    return bin_dir, opener_script, oauth_browser, opened_log, mpris_log


def test_system_config_discovery(smoke_bin: str, tmp: Path) -> None:
    user_cfg = tmp / "user_cfg"
    etc_dir = tmp / "etc_sonit"
    share_dir = tmp / "share_sonit"
    etc_dir.mkdir()
    share_dir.mkdir()

    (share_dir / "google_client_secret.json").write_text(
        json.dumps({"installed": {"client_id": "share-id", "client_secret": "share-sec"}}),
        encoding="utf-8",
    )
    env = _loopback_env()
    env["XDG_CONFIG_HOME"] = str(user_cfg)
    env["SONIT_SYSTEM_CONFIG_DIRS"] = f"{etc_dir}:{share_dir}"
    assert run_json(smoke_bin, ["--client-config"], env)["client_id"] == "share-id"

    (etc_dir / "google_client_secret.json").write_text(
        json.dumps({"installed": {"client_id": "etc-id", "client_secret": "etc-sec"}}),
        encoding="utf-8",
    )
    assert run_json(smoke_bin, ["--client-config"], env)["client_id"] == "etc-id"

    user_sonit = user_cfg / "sonit"
    user_sonit.mkdir(parents=True)
    (user_sonit / "google_client_secret.json").write_text(
        json.dumps({"installed": {"client_id": "user-id", "client_secret": "user-sec"}}),
        encoding="utf-8",
    )
    assert run_json(smoke_bin, ["--client-config"], env)["client_id"] == "user-id"


def main() -> int:
    if len(sys.argv) not in {2, 3}:
        print("usage: youtube_music_smoke.py SMOKE_BIN [UI_BIN]", file=sys.stderr)
        return 2

    smoke_bin = sys.argv[1]
    ui_bin = sys.argv[2] if len(sys.argv) == 3 else None

    with tempfile.TemporaryDirectory(prefix="sonit-ytm-cpp-") as tmp_dir:
        tmp = Path(tmp_dir)
        test_system_config_discovery(smoke_bin, tmp)
        print("[ok] native C++ system-wide OS client config discovery (/etc & /usr/share)")

        with MockGoogleYouTubeServer() as server:
            bin_dir, opener_script, oauth_browser, opened_log, mpris_log = make_mock_tools(tmp)
            token_path = tmp / "google_tokens.json"
            pkg_share = tmp / "pkg_share"
            pkg_share.mkdir()
            (pkg_share / "google_client_secret.json").write_text(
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

            env = _loopback_env()
            env["SONIT_GOOGLE_TOKENS"] = str(token_path)
            env["SONIT_SYSTEM_CONFIG_DIRS"] = str(pkg_share)
            env["XDG_CONFIG_HOME"] = str(tmp / "empty_xdg")
            env["SONIT_GOOGLE_AUTH_URL"] = f"{server.base_url}/auth"
            env["SONIT_GOOGLE_TOKEN_URL"] = f"{server.base_url}/token"
            env["SONIT_GOOGLE_USERINFO_URL"] = f"{server.base_url}/userinfo"
            env["SONIT_YOUTUBE_API_BASE"] = f"{server.base_url}/youtube/v3"
            env["SONIT_OAUTH_OPEN_CMD"] = str(oauth_browser)
            env["SONIT_OPEN_CMD"] = str(opener_script)
            env["PATH"] = f"{bin_dir}:{env.get('PATH', '')}"

            # 1. Native C++ OAuth 2.0 PKCE login + 0600 token file + auto-refresh.
            login_res = run_json(smoke_bin, ["--google-login"], env)
            assert login_res["authenticated"] is True
            assert login_res["email"] == "listener@gmail.com"
            assert stat.S_IMODE(token_path.stat().st_mode) == 0o600

            # Force expiry and verify auto-refresh on next API call.
            stored = json.loads(token_path.read_text(encoding="utf-8"))
            stored["expires_at"] = time.time() - 10
            token_path.write_text(json.dumps(stored), encoding="utf-8")

            ping = run_json(smoke_bin, ["--ping"], env)
            assert ping["provider"] == "youtube_music"
            assert ping["playback_mode"] == "handoff_mpris"
            assert ping["account"] == "listener@gmail.com"
            assert server.refresh_calls == 1
            assert stat.S_IMODE(token_path.stat().st_mode) == 0o600
            print("[ok] native C++ google oauth2 pkce + 0600 token store + auto-refresh")

            # 2. Native C++ YouTube Data API v3 + official handoff + MPRIS.
            liked = run_json(smoke_bin, ["--search", ""], env)
            assert liked[0]["title"] == "Midnight Synth"
            assert liked[0]["artist"] == "Wave Runner"
            assert liked[0]["duration"] == 222
            srch = run_json(smoke_bin, ["--search", "synthwave"], env)
            assert "Match for synthwave" in srch[0]["title"]
            pls = run_json(smoke_bin, ["--playlists"], env)
            assert pls[0]["id"] == "LL" and pls[1]["name"] == "Coding Focus"
            pl_items = run_json(smoke_bin, ["--playlist-tracks", "PLfocus001"], env)
            assert pl_items[0]["title"] == "Deep Space Flow"
            res = run_json(smoke_bin, ["--resolve", "dQw4w9WgXcQ"], env)
            assert res["mode"] == "handoff"
            assert res["url"] == "https://music.youtube.com/watch?v=dQw4w9WgXcQ"
            handoff = run_json(smoke_bin, ["--handoff", "dQw4w9WgXcQ"], env)
            assert handoff["opened"] is True
            st = run_json(smoke_bin, ["--mpris-status"], env)
            assert st["active"] is True and st["status"] == "Playing"
            ctrl = run_json(smoke_bin, ["--mpris-control", "play_pause"], env)
            assert ctrl["ok"] is True

            deadline = time.monotonic() + 3.0
            while not opened_log.exists() and time.monotonic() < deadline:
                time.sleep(0.05)
            assert "https://music.youtube.com/watch?v=dQw4w9WgXcQ" in opened_log.read_text(encoding="utf-8")
            assert "play-pause" in mpris_log.read_text(encoding="utf-8")
            print("[ok] native C++ youtube data api v3 + official handoff + mpris")

            # 3. Native C++ hybrid-ui PTY test: companion mode + in-app login (g) / logout (G).
            if ui_bin:
                opened_log.unlink(missing_ok=True)
                mpris_log.unlink(missing_ok=True)

                ui_env = dict(env)
                ui_env["TERM"] = "xterm-256color"
                ui_env["NO_COLOR"] = ""

                master, slave = pty.openpty()
                termios.tcsetwinsize(slave, (30, 110))
                proc = subprocess.Popen(
                    [ui_bin, "--ao", "null"],
                    stdin=slave,
                    stdout=slave,
                    stderr=subprocess.PIPE,
                    env=ui_env,
                )
                os.close(slave)
                try:
                    read_until(master, [b"SONIT", b"listener@gmail.com", b"Midnight Synth"])
                    os.write(master, b"\r")  # handoff first liked song
                    read_until(master, [b"Playing", b"chromium.instance1234"])
                    os.write(master, b" ")  # MPRIS play-pause
                    os.write(master, b"p")  # load playlists
                    read_until(master, [b"Coding Focus"])
                    os.write(master, b"G")  # sign out in-app!
                    read_until(master, [b"[Local]"])
                    assert not token_path.exists()
                    os.write(master, b"g")  # sign back in in-app!
                    read_until(master, [b"listener@gmail.com", b"Midnight Synth"])
                    assert token_path.is_file()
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
                print("[ok] native C++ hybrid-ui companion + in-app login (g) & logout (G) pty")

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
