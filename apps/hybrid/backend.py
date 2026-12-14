#!/usr/bin/env python3
"""SONIT hybrid sidecar.

Reads one JSON request per line on stdin and writes one JSON reply per line on
stdout. Only stdout carries protocol data; diagnostics go to stderr so a
wayward warning can never corrupt the pipe.

Supports plug-in music providers selected via environment variables:
  - YouTube Music Companion (Google OAuth 2.0 + YouTube Data API v3 + official
    browser/PWA handoff + Linux MPRIS control)
  - Subsonic / OpenSubsonic (Navidrome, Gonic, Airsonic, Ampache)
  - Jellyfin
  - Local filesystem library (fallback when no remote provider is configured)
"""

from __future__ import annotations

import json
import sys
import threading
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

# Ensure sibling `providers` package is importable regardless of cwd.
_HERE = str(Path(__file__).resolve().parent)
if _HERE not in sys.path:
    sys.path.insert(0, _HERE)

from providers import (  # noqa: E402
    MprisController,
    Provider,
    create_provider,
    open_official_player,
)
from providers.base import clamp_limit, redact_url  # noqa: E402

_REPLY_LOCK = threading.Lock()


def log(message: str) -> None:
    print(f"[backend] {redact_url(message)}", file=sys.stderr, flush=True)


def reply_line(reply: dict) -> None:
    encoded = json.dumps(reply, separators=(",", ":"))
    with _REPLY_LOCK:
        print(encoded, flush=True)


def init_provider() -> tuple[Provider | None, str | None]:
    try:
        return create_provider(), None
    except Exception as error:  # noqa: BLE001 - surface config errors to UI
        return None, redact_url(str(error))


def handle(
    provider: Provider | None,
    mpris: MprisController,
    init_error: str | None,
    request: dict,
) -> object:
    command = request.get("cmd")

    if command == "mpris_status":
        return mpris.status()
    if command == "mpris_control":
        action = request.get("action")
        if not isinstance(action, str):
            raise ValueError("mpris_control requires a string action")
        return mpris.control(action)

    if provider is None:
        raise RuntimeError(init_error or "provider failed to initialize")

    if command == "ping":
        return provider.ping()
    if command == "search":
        query = str(request.get("query", ""))
        limit = clamp_limit(request.get("limit", 50))
        return provider.search(query, limit=limit)
    if command == "liked":
        limit = clamp_limit(request.get("limit", 50))
        liked_fn = getattr(provider, "liked_songs", None)
        if callable(liked_fn):
            return liked_fn(limit=limit)
        return provider.search("", limit=limit)
    if command == "playlists":
        return provider.playlists()
    if command == "playlist_tracks":
        playlist_id = request.get("id")
        if not isinstance(playlist_id, str):
            raise ValueError("playlist_tracks requires a string id")
        limit = clamp_limit(request.get("limit", 200), default=200)
        return provider.playlist_tracks(playlist_id, limit=limit)
    if command == "resolve":
        track_id = request.get("id")
        if not isinstance(track_id, str):
            raise ValueError("resolve requires a string id")
        return provider.resolve(track_id)
    if command == "handoff":
        track_id = request.get("id")
        if not isinstance(track_id, str):
            raise ValueError("handoff requires a string id")
        resolved = provider.resolve(track_id)
        url = str(resolved.get("url", ""))
        opened = open_official_player(url)
        return {
            "opened": bool(opened.get("opened", True)),
            "url": opened["url"],
            "title": str(resolved.get("title", "")),
        }

    raise ValueError(f"unknown command: {command!r}")


def _process_request(
    provider: Provider | None,
    mpris: MprisController,
    init_error: str | None,
    request: dict,
) -> None:
    reply: dict = {}
    if "request_id" in request:
        reply["request_id"] = request["request_id"]

    try:
        reply.update(
            {"ok": True, "result": handle(provider, mpris, init_error, request)}
        )
    except Exception as error:  # noqa: BLE001 - report every failure to the client
        reply.update({"ok": False, "error": redact_url(str(error))})

    try:
        reply_line(reply)
    except BrokenPipeError:
        pass


def main() -> None:
    provider, init_error = init_provider()
    mpris = MprisController()
    if provider is not None:
        summary = getattr(provider, "summary", lambda: provider.name)()
        log(f"ready; provider={provider.name} ({summary})")
    else:
        log(f"configuration error: {init_error}")

    with ThreadPoolExecutor(max_workers=4, thread_name_prefix="sonit-req") as pool:
        for raw in sys.stdin:
            line = raw.strip()
            if not line:
                continue

            try:
                request = json.loads(line)
            except json.JSONDecodeError as error:
                reply_line({"ok": False, "error": f"bad json: {error}"})
                continue

            if not isinstance(request, dict):
                reply_line({"ok": False, "error": "request must be an object"})
                continue

            if request.get("cmd") == "shutdown":
                reply: dict = {"ok": True, "result": {"bye": True}}
                if "request_id" in request:
                    reply["request_id"] = request["request_id"]
                reply_line(reply)
                return

            pool.submit(_process_request, provider, mpris, init_error, request)


if __name__ == "__main__":
    try:
        main()
    except BrokenPipeError:
        pass
    except KeyboardInterrupt:
        pass
