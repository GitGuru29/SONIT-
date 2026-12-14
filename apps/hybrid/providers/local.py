"""Local filesystem audio library provider."""

from __future__ import annotations

import os
from collections.abc import Mapping
from pathlib import Path

from .base import Provider, clamp_limit

AUDIO_EXTENSIONS = frozenset(
    {
        ".mp3",
        ".flac",
        ".ogg",
        ".opus",
        ".m4a",
        ".aac",
        ".wav",
    }
)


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


def _matches(track: dict, tokens: list[str]) -> bool:
    haystack = " ".join(
        (track["title"], track["artist"], track["album"], track["path"])
    ).lower()
    return all(token in haystack for token in tokens)


class LocalProvider(Provider):
    """Indexes local audio files under SONIT_LIBRARY (default: ~/Music)."""

    name = "local"

    def __init__(self, root: Path | None = None, env: Mapping[str, str] | None = None) -> None:
        source = os.environ if env is None else env
        if root is not None:
            self.root = root
        else:
            configured = source.get("SONIT_LIBRARY", "").strip()
            self.root = Path(configured).expanduser() if configured else Path.home() / "Music"
        self._tracks = scan_library(self.root)
        self._by_id = {track["id"]: track for track in self._tracks}

    def summary(self) -> str:
        return f"local library {self.root} ({len(self._tracks)} tracks)"

    def ping(self) -> dict:
        return {
            "pong": True,
            "provider": self.name,
            "library": str(self.root),
            "tracks": len(self._tracks),
        }

    def search(self, query: str, limit: int = 50) -> list[dict]:
        bounded = clamp_limit(limit)
        tokens = query.strip().lower().split()
        found = [track for track in self._tracks if _matches(track, tokens)]
        return found[:bounded]

    def playlists(self) -> list[dict]:
        return [
            {
                "id": "local",
                "name": "Local Library",
                "track_count": len(self._tracks),
            }
        ]

    def playlist_tracks(self, playlist_id: str, limit: int = 200) -> list[dict]:
        if playlist_id != "local":
            raise ValueError(f"unknown local playlist: {playlist_id!r}")
        return self._tracks[: clamp_limit(limit, default=200)]

    def resolve(self, track_id: str) -> dict:
        if not isinstance(track_id, str):
            raise ValueError("resolve requires a string id")

        if track_id not in self._by_id:
            # Also reject unindexed paths or non-audio files.
            path = Path(track_id)
            if not path.is_file() or path.suffix.lower() not in AUDIO_EXTENSIONS:
                raise ValueError(f"not a playable local track: {track_id}")
            try:
                path.resolve().relative_to(self.root.resolve())
            except ValueError as error:
                raise ValueError(f"not a playable local track: {track_id}") from error
            return {"url": str(path), "title": path.stem}

        track = self._by_id[track_id]
        path = Path(track["path"])
        if not path.is_file() or path.suffix.lower() not in AUDIO_EXTENSIONS:
            raise ValueError(f"not a playable local track: {track_id}")
        return {"url": str(path), "title": track["title"] or path.stem}

