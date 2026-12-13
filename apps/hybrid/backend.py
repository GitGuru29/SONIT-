#!/usr/bin/env python3
"""SONIT hybrid sidecar.

Reads one JSON request per line on stdin and writes one JSON reply per line on
stdout. Only stdout carries protocol data; diagnostics go to stderr so a
wayward warning can never corrupt the pipe.

Phase 2 keeps the data source deliberately small and local: it indexes audio
files under SONIT_LIBRARY (default: ~/Music). The ``resolve`` command only
returns paths that exist inside that library. Any other resolver belongs in a
separate, provider-specific module -- not here.
"""

from __future__ import annotations

import json
import os
import sys
from pathlib import Path

AUDIO_EXTENSIONS = {
    ".mp3",
    ".flac",
    ".ogg",
    ".opus",
    ".m4a",
    ".aac",
    ".wav",
}


def log(message: str) -> None:
    print(f"[backend] {message}", file=sys.stderr, flush=True)


def library_root() -> Path:
    configured = os.environ.get("SONIT_LIBRARY")
    if configured:
        return Path(configured).expanduser()
    return Path.home() / "Music"


def guess_metadata(path: Path) -> tuple[str, str]:
    """Return (title, artist) from a filename like 'Artist - Title.ext'."""
    stem = path.stem.strip()
    if " - " in stem:
        artist, title = stem.split(" - ", 1)
        if artist.strip() and title.strip():
            return title.strip(), artist.strip()
    return stem, ""


def scan_library(root: Path) -> list[dict]:
    if not root.is_dir():
        return []

    tracks: list[dict] = []
    for path in sorted(root.rglob("*")):
        if not path.is_file() or path.suffix.lower() not in AUDIO_EXTENSIONS:
            continue
        try:
            path.stat()
        except OSError:
            continue
        title, artist = guess_metadata(path)
        tracks.append(
            {
                "id": str(path),
                "title": title,
                "artist": artist,
                "album": path.parent.name,
                "duration": 0,
                "path": str(path),
            }
        )
    return tracks


LIBRARY = scan_library(library_root())


def matches(track: dict, tokens: list[str]) -> bool:
    haystack = " ".join(
        (track["title"], track["artist"], track["album"], track["path"])
    ).lower()
    return all(token in haystack for token in tokens)


def cmd_ping(_request: dict) -> dict:
    return {
        "pong": True,
        "library": str(library_root()),
        "tracks": len(LIBRARY),
    }


def cmd_search(request: dict) -> list[dict]:
    query = str(request.get("query", "")).strip().lower()
    try:
        limit = int(request.get("limit", 50))
    except (TypeError, ValueError):
        limit = 50
    limit = max(1, min(limit, 200))

    tokens = query.split()
    found = [track for track in LIBRARY if matches(track, tokens)]
    return found[:limit]


def cmd_playlists(_request: dict) -> list[dict]:
    return [{"id": "local", "name": "Local Library", "track_count": len(LIBRARY)}]


def cmd_resolve(request: dict) -> dict:
    track_id = request.get("id")
    if not isinstance(track_id, str):
        raise ValueError("resolve requires a string id")

    path = Path(track_id)
    if not path.is_file() or path.suffix.lower() not in AUDIO_EXTENSIONS:
        raise ValueError(f"not a playable local track: {track_id}")

    return {"url": str(path), "title": path.stem}


COMMANDS = {
    "ping": cmd_ping,
    "search": cmd_search,
    "playlists": cmd_playlists,
    "resolve": cmd_resolve,
}


def handle(request: dict) -> object:
    command = request.get("cmd")
    handler = COMMANDS.get(command)
    if handler is None:
        raise ValueError(f"unknown command: {command!r}")
    return handler(request)


def reply_line(reply: dict) -> None:
    print(json.dumps(reply, separators=(",", ":")), flush=True)


def main() -> None:
    log(f"ready; library {library_root()} ({len(LIBRARY)} tracks)")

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

        reply: dict = {}
        if "request_id" in request:
            reply["request_id"] = request["request_id"]

        if request.get("cmd") == "shutdown":
            reply.update({"ok": True, "result": {"bye": True}})
            reply_line(reply)
            return

        try:
            reply.update({"ok": True, "result": handle(request)})
        except Exception as error:  # noqa: BLE001 - report every failure to the client
            reply.update({"ok": False, "error": str(error)})

        reply_line(reply)


if __name__ == "__main__":
    try:
        main()
    except BrokenPipeError:
        pass
    except KeyboardInterrupt:
        pass
