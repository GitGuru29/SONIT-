#!/usr/bin/env python3
"""End-to-end smoke tests for Subsonic/Navidrome and Jellyfin streaming providers.

Spins up local HTTP mock servers on loopback (127.0.0.1:0) that validate
Subsonic salted-MD5 auth and Jellyfin token/password auth and stream generated
WAV audio over HTTP directly into libmpv via hybrid-smoke, hybrid-player-smoke,
and hybrid-ui. Needs neither internet access nor audio hardware (ao=null).
"""

from __future__ import annotations

import hashlib
import io
import json
import math
import os
import pty
import select
import signal
import struct
import subprocess
import sys
import termios
import threading
import time
import urllib.parse
import wave
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

HYBRID_DIR = Path(__file__).resolve().parent.parent
if str(HYBRID_DIR) not in sys.path:
    sys.path.insert(0, str(HYBRID_DIR))

from providers import (  # noqa: E402
    JellyfinProvider,
    LocalProvider,
    SubsonicProvider,
    create_provider,
)
from providers.base import redact_url, validate_remote_id  # noqa: E402


def make_wav_bytes(frequency: float, seconds: float, rate: int = 8000) -> bytes:
    frames = int(rate * seconds)
    buf = io.BytesIO()
    with wave.open(buf, "wb") as handle:
        handle.setnchannels(1)
        handle.setsampwidth(2)
        handle.setframerate(rate)
        data = bytearray()
        for index in range(frames):
            sample = int(
                0.2 * 32767 * math.sin(2 * math.pi * frequency * index / rate)
            )
            data += struct.pack("<h", sample)
        handle.writeframes(data)
    return buf.getvalue()


TRACK_AUDIO = {
    "trk-1": make_wav_bytes(440.0, seconds=5.0),
    "trk-2": make_wav_bytes(660.0, seconds=1.0),
}


class MockSubsonicServer:
    def __init__(self, user: str = "alice", password: str = "s3cr3t-pass") -> None:
        self.user = user
        self.password = password
        self.stream_hits: list[str] = []
        self.delay_seconds = 0.0

        parent = self

        class Handler(BaseHTTPRequestHandler):
            def log_message(self, format: str, *args: object) -> None:
                return

            def _send_json(self, status: int, payload: dict) -> None:
                body = json.dumps(payload).encode("utf-8")
                self.send_response(status)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

            def _check_auth(self, params: dict[str, list[str]]) -> bool:
                user = (params.get("u") or [""])[0]
                token = (params.get("t") or [""])[0]
                salt = (params.get("s") or [""])[0]
                if user != parent.user or not token or not salt:
                    return False
                expected = hashlib.md5(
                    (parent.password + salt).encode("utf-8")
                ).hexdigest()
                return token == expected

            def do_GET(self) -> None:
                parsed = urllib.parse.urlsplit(self.path)
                params = urllib.parse.parse_qs(parsed.query, keep_blank_values=True)
                if not self._check_auth(params):
                    self._send_json(
                        200,
                        {
                            "subsonic-response": {
                                "status": "failed",
                                "version": "1.16.1",
                                "error": {
                                    "code": 40,
                                    "message": "Wrong username or password",
                                },
                            }
                        },
                    )
                    return

                songs = [
                    {
                        "id": "trk-1",
                        "title": "Subsonic Alpha",
                        "artist": "Navidrome Band",
                        "album": "Open Records",
                        "duration": 5,
                    },
                    {
                        "id": "trk-2",
                        "title": "Subsonic Beta",
                        "artist": "Navidrome Band",
                        "album": "Open Records",
                        "duration": 1,
                    },
                ]

                if parsed.path == "/rest/ping.view":
                    self._send_json(
                        200,
                        {
                            "subsonic-response": {
                                "status": "ok",
                                "version": "1.16.1",
                                "type": "navidrome",
                                "serverVersion": "0.55.0",
                            }
                        },
                    )
                elif parsed.path == "/rest/search3.view":
                    query = (params.get("query") or [""])[0].lower()
                    matched = [
                        s
                        for s in songs
                        if not query
                        or query in s["title"].lower()
                        or query in s["artist"].lower()
                    ]
                    self._send_json(
                        200,
                        {
                            "subsonic-response": {
                                "status": "ok",
                                "version": "1.16.1",
                                "searchResult3": {"song": matched},
                            }
                        },
                    )
                elif parsed.path == "/rest/getRandomSongs.view":
                    self._send_json(
                        200,
                        {
                            "subsonic-response": {
                                "status": "ok",
                                "version": "1.16.1",
                                "randomSongs": {"song": songs},
                            }
                        },
                    )
                elif parsed.path == "/rest/getPlaylists.view":
                    self._send_json(
                        200,
                        {
                            "subsonic-response": {
                                "status": "ok",
                                "version": "1.16.1",
                                "playlists": {
                                    "playlist": [
                                        {
                                            "id": "pl-1",
                                            "name": "Late Night",
                                            "songCount": 2,
                                        }
                                    ]
                                },
                            }
                        },
                    )
                elif parsed.path == "/rest/getPlaylist.view":
                    self._send_json(
                        200,
                        {
                            "subsonic-response": {
                                "status": "ok",
                                "version": "1.16.1",
                                "playlist": {
                                    "id": "pl-1",
                                    "name": "Late Night",
                                    "entry": songs,
                                },
                            }
                        },
                    )
                elif parsed.path == "/rest/stream.view":
                    if parent.delay_seconds > 0:
                        time.sleep(parent.delay_seconds)
                    track_id = (params.get("id") or [""])[0]
                    audio = TRACK_AUDIO.get(track_id)
                    if audio is None:
                        self.send_response(404)
                        self.end_headers()
                        return
                    parent.stream_hits.append(track_id)
                    self.send_response(200)
                    self.send_header("Content-Type", "audio/wav")
                    self.send_header("Content-Length", str(len(audio)))
                    self.send_header("Accept-Ranges", "bytes")
                    self.end_headers()
                    try:
                        self.wfile.write(audio)
                    except BrokenPipeError:
                        pass
                else:
                    self.send_response(404)
                    self.end_headers()

        self._server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self._thread = threading.Thread(target=self._server.serve_forever, daemon=True)

    @property
    def url(self) -> str:
        host, port = self._server.server_address
        return f"http://{host}:{port}"

    def __enter__(self) -> MockSubsonicServer:
        self._thread.start()
        return self

    def __exit__(self, *_exc: object) -> None:
        self._server.shutdown()
        self._server.server_close()


class MockJellyfinServer:
    def __init__(
        self,
        user: str = "bob",
        password: str = "jf-pass",
        token: str = "jf-token-xyz",
        user_id: str = "user-42",
    ) -> None:
        self.user = user
        self.password = password
        self.token = token
        self.user_id = user_id
        self.stream_hits: list[str] = []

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

            def _is_authed(self, params: dict[str, list[str]]) -> bool:
                if self.headers.get("X-Emby-Token") == parent.token:
                    return True
                if (params.get("api_key") or [""])[0] == parent.token:
                    return True
                auth = self.headers.get("Authorization", "")
                return f'Token="{parent.token}"' in auth

            def do_POST(self) -> None:
                if self.path != "/Users/AuthenticateByName":
                    self.send_response(404)
                    self.end_headers()
                    return
                length = int(self.headers.get("Content-Length", "0"))
                body = json.loads(self.rfile.read(length).decode("utf-8"))
                if body.get("Username") != parent.user or body.get("Pw") != parent.password:
                    self.send_response(401)
                    self.end_headers()
                    return
                self._send_json(
                    200,
                    {
                        "AccessToken": parent.token,
                        "User": {"Id": parent.user_id, "Name": parent.user},
                    },
                )

            def do_GET(self) -> None:
                parsed = urllib.parse.urlsplit(self.path)
                params = urllib.parse.parse_qs(parsed.query, keep_blank_values=True)

                if parsed.path == "/System/Info/Public":
                    self._send_json(
                        200,
                        {"ServerName": "Home Jellyfin", "Version": "10.9.11"},
                    )
                    return

                if not self._is_authed(params):
                    self.send_response(401)
                    self.end_headers()
                    return

                items = [
                    {
                        "Id": "trk-1",
                        "Name": "Jellyfin Alpha",
                        "Artists": ["Jelly Artist"],
                        "Album": "Self Hosted",
                        "RunTimeTicks": 50_000_000,
                    },
                    {
                        "Id": "trk-2",
                        "Name": "Jellyfin Beta",
                        "Artists": ["Jelly Artist"],
                        "Album": "Self Hosted",
                        "RunTimeTicks": 10_000_000,
                    },
                ]

                if parsed.path == "/Users/Me":
                    self._send_json(200, {"Id": parent.user_id, "Name": parent.user})
                elif parsed.path == f"/Users/{parent.user_id}":
                    self._send_json(200, {"Id": parent.user_id, "Name": parent.user})
                elif parsed.path == f"/Users/{parent.user_id}/Items":
                    include = (params.get("IncludeItemTypes") or [""])[0]
                    if include == "Playlist":
                        self._send_json(
                            200,
                            {
                                "Items": [
                                    {
                                        "Id": "jf-pl-1",
                                        "Name": "Chill Mix",
                                        "ChildCount": 2,
                                    }
                                ]
                            },
                        )
                    else:
                        term = (params.get("SearchTerm") or [""])[0].lower()
                        matched = [
                            item
                            for item in items
                            if not term or term in item["Name"].lower()
                        ]
                        self._send_json(200, {"Items": matched})
                elif parsed.path == "/Playlists/jf-pl-1/Items":
                    self._send_json(200, {"Items": items})
                elif parsed.path.startswith("/Audio/") and parsed.path.endswith("/stream"):
                    track_id = parsed.path.split("/")[2]
                    audio = TRACK_AUDIO.get(track_id)
                    if audio is None:
                        self.send_response(404)
                        self.end_headers()
                        return
                    parent.stream_hits.append(track_id)
                    self.send_response(200)
                    self.send_header("Content-Type", "audio/wav")
                    self.send_header("Content-Length", str(len(audio)))
                    self.send_header("Accept-Ranges", "bytes")
                    self.end_headers()
                    try:
                        self.wfile.write(audio)
                    except BrokenPipeError:
                        pass
                else:
                    self.send_response(404)
                    self.end_headers()

        self._server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self._thread = threading.Thread(target=self._server.serve_forever, daemon=True)

    @property
    def url(self) -> str:
        host, port = self._server.server_address
        return f"http://{host}:{port}"

    def __enter__(self) -> MockJellyfinServer:
        self._thread.start()
        return self

    def __exit__(self, *_exc: object) -> None:
        self._server.shutdown()
        self._server.server_close()


def test_unit_helpers() -> None:
    redacted = redact_url(
        "failed GET https://host/rest/stream.view?id=1&t=secret&s=salt&api_key=abc"
    )
    assert "secret" not in redacted and "salt" not in redacted and "abc" not in redacted
    assert "REDACTED" in redacted

    assert validate_remote_id("trk-1") == "trk-1"
    for bad in ("", " ", "../etc/passwd", "a/b", "a?b=1", "a#b", 123):
        try:
            validate_remote_id(bad)
        except ValueError:
            pass
        else:
            raise AssertionError(f"expected ValueError for {bad!r}")

    assert isinstance(create_provider({}), LocalProvider)
    assert isinstance(
        create_provider(
            {
                "SONIT_SUBSONIC_URL": "http://127.0.0.1:4533",
                "SONIT_SUBSONIC_USER": "u",
                "SONIT_SUBSONIC_PASSWORD": "p",
            }
        ),
        SubsonicProvider,
    )
    assert isinstance(
        create_provider(
            {
                "SONIT_JELLYFIN_URL": "http://127.0.0.1:8096",
                "SONIT_JELLYFIN_API_KEY": "k",
            }
        ),
        JellyfinProvider,
    )
    assert isinstance(
        create_provider(
            {
                "SONIT_PROVIDER": "local",
                "SONIT_SUBSONIC_URL": "http://127.0.0.1:4533",
            }
        ),
        LocalProvider,
    )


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
                f"timed out waiting for {needles!r}; last output: {data[-400:]!r}"
            )
        readable = select.select([master], [], [], remaining)[0]
        if not readable:
            continue
        chunk = os.read(master, 65536)
        if not chunk:
            break
        data += chunk
    return data


def _loopback_env(base: dict[str, str] | None = None) -> dict[str, str]:
    env = dict(os.environ if base is None else base)
    for key in ("SONIT_PROVIDER", "SONIT_SUBSONIC_URL", "SONIT_NAVIDROME_URL", "SONIT_JELLYFIN_URL"):
        env.pop(key, None)
    # Ensure loopback mock server requests are not sent to any ambient proxy.
    existing = env.get("NO_PROXY") or env.get("no_proxy") or ""
    bypass = "127.0.0.1,localhost"
    merged = f"{existing},{bypass}" if existing else bypass
    env["NO_PROXY"] = merged
    env["no_proxy"] = merged
    return env


def test_subsonic(
    smoke_bin: str, player_bin: str, ui_bin: str | None, backend: str, python: str
) -> None:
    with MockSubsonicServer() as server:
        env = _loopback_env()
        env["SONIT_SUBSONIC_URL"] = server.url
        env["SONIT_SUBSONIC_USER"] = server.user
        env["SONIT_SUBSONIC_PASSWORD"] = server.password

        # 1. Playlists + playlist_tracks + bad password check via sidecar JSON.
        replies = run_sidecar_commands(
            python,
            backend,
            env,
            [
                {"request_id": 1, "cmd": "ping"},
                {"request_id": 2, "cmd": "playlists"},
                {"request_id": 3, "cmd": "playlist_tracks", "id": "pl-1"},
                {"request_id": 4, "cmd": "shutdown"},
            ],
        )
        assert replies[0]["ok"] and replies[0]["result"]["provider"] == "subsonic"
        assert replies[1]["ok"] and replies[1]["result"][0]["name"] == "Late Night"
        assert replies[2]["ok"] and len(replies[2]["result"]) == 2

        bad_env = dict(env)
        bad_env["SONIT_SUBSONIC_PASSWORD"] = "wrong"
        bad_replies = run_sidecar_commands(
            python,
            backend,
            bad_env,
            [{"request_id": 1, "cmd": "ping"}, {"request_id": 2, "cmd": "shutdown"}],
        )
        assert not bad_replies[0]["ok"]
        assert "Wrong username or password" in bad_replies[0]["error"]

        # 2. C++ hybrid-smoke over Subsonic.
        smoke = subprocess.run(
            [smoke_bin, backend, "--python", python, "--query", ""],
            capture_output=True,
            text=True,
            env=env,
            timeout=20,
        )
        assert smoke.returncode == 0, smoke.stderr
        assert '"provider": "subsonic"' in smoke.stdout
        assert "stream.view" in smoke.stdout

        # 3. C++ hybrid-player-smoke: real HTTP streaming into libmpv + 75% prefetch + EOF advance.
        player = subprocess.run(
            [
                player_bin,
                backend,
                "--python",
                python,
                "--query",
                "",
                "--ao",
                "null",
                "--speed",
                "1",
                "--timeout",
                "25",
            ],
            capture_output=True,
            text=True,
            env=env,
            timeout=40,
        )
        assert player.returncode == 0, player.stdout + player.stderr
        assert player.stdout.count("[start]") == 2, player.stdout
        assert "[prefetch] 1 Subsonic Beta" in player.stdout, player.stdout
        assert "[finished]" in player.stdout, player.stdout
        assert "trk-1" in server.stream_hits and "trk-2" in server.stream_hits

        # 4. C++ hybrid-ui over PTY: non-blocking load + no credential leak in terminal output.
        if ui_bin:
            server.delay_seconds = 0.25
            ui_env = dict(env)
            ui_env["TERM"] = "xterm-256color"
            ui_env["NO_COLOR"] = ""
            master, slave = pty.openpty()
            termios.tcsetwinsize(slave, (30, 100))
            proc = subprocess.Popen(
                [ui_bin, backend, "--python", python, "--ao", "null", "--speed", "1"],
                stdin=slave,
                stdout=slave,
                stderr=subprocess.PIPE,
                env=ui_env,
            )
            os.close(slave)
            captured = b""
            try:
                captured += read_until(master, [b"SONIT", b"Subsonic Alpha"])
                os.write(master, b"\r")
                captured += read_until(master, [b"Playing"])
                os.write(master, b"q")
                deadline = time.monotonic() + 10
                while proc.poll() is None and time.monotonic() < deadline:
                    if select.select([master], [], [], 0.1)[0]:
                        try:
                            chunk = os.read(master, 65536)
                            if not chunk:
                                break
                            captured += chunk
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
            assert b"stream.view" not in captured, "raw stream URL leaked to terminal UI"
            assert b"s3cr3t-pass" not in captured, "password leaked to terminal UI"


def test_jellyfin(
    smoke_bin: str, player_bin: str, backend: str, python: str
) -> None:
    with MockJellyfinServer() as server:
        # Test password auth (AuthenticateByName) + full HTTP playback.
        env = _loopback_env()
        env["SONIT_JELLYFIN_URL"] = server.url
        env["SONIT_JELLYFIN_USER"] = server.user
        env["SONIT_JELLYFIN_PASSWORD"] = server.password

        replies = run_sidecar_commands(
            python,
            backend,
            env,
            [
                {"request_id": 1, "cmd": "ping"},
                {"request_id": 2, "cmd": "playlists"},
                {"request_id": 3, "cmd": "playlist_tracks", "id": "jf-pl-1"},
                {"request_id": 4, "cmd": "shutdown"},
            ],
        )
        assert replies[0]["ok"] and replies[0]["result"]["provider"] == "jellyfin"
        assert replies[1]["ok"] and replies[1]["result"][0]["name"] == "Chill Mix"
        assert replies[2]["ok"] and len(replies[2]["result"]) == 2

        # Test API key auth with automatic /Users/Me discovery.
        key_env = _loopback_env()
        key_env["SONIT_JELLYFIN_URL"] = server.url
        key_env["SONIT_JELLYFIN_API_KEY"] = server.token

        smoke = subprocess.run(
            [smoke_bin, backend, "--python", python, "--query", ""],
            capture_output=True,
            text=True,
            env=key_env,
            timeout=20,
        )
        assert smoke.returncode == 0, smoke.stderr
        assert '"provider": "jellyfin"' in smoke.stdout
        assert "/Audio/trk-1/stream" in smoke.stdout

        # Full HTTP streaming playback via libmpv + 75% prefetch + EOF advance.
        player = subprocess.run(
            [
                player_bin,
                backend,
                "--python",
                python,
                "--query",
                "",
                "--ao",
                "null",
                "--speed",
                "1",
                "--timeout",
                "25",
            ],
            capture_output=True,
            text=True,
            env=env,
            timeout=40,
        )
        assert player.returncode == 0, player.stdout + player.stderr
        assert player.stdout.count("[start]") == 2, player.stdout
        assert "[prefetch] 1 Jellyfin Beta" in player.stdout, player.stdout
        assert "[finished]" in player.stdout, player.stdout
        assert "trk-1" in server.stream_hits and "trk-2" in server.stream_hits


def main() -> int:
    if len(sys.argv) not in {5, 6}:
        print(
            "usage: providers_smoke.py SMOKE_BIN PLAYER_BIN BACKEND PYTHON [UI_BIN]",
            file=sys.stderr,
        )
        return 2

    smoke_bin, player_bin, backend, python = sys.argv[1:5]
    ui_bin = sys.argv[5] if len(sys.argv) == 6 else None

    test_unit_helpers()
    print("[ok] provider unit helpers")
    test_subsonic(smoke_bin, player_bin, ui_bin, backend, python)
    print("[ok] subsonic/navidrome end-to-end streaming")
    test_jellyfin(smoke_bin, player_bin, backend, python)
    print("[ok] jellyfin end-to-end streaming")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
