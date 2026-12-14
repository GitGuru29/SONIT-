"""Subsonic / OpenSubsonic REST API provider (Navidrome, Gonic, Airsonic, Ampache)."""

from __future__ import annotations

import hashlib
import json
import os
import secrets
import threading
import urllib.error
import urllib.parse
import urllib.request
from collections.abc import Mapping

from .base import (
    Provider,
    build_ssl_context,
    clamp_limit,
    parse_timeout,
    redact_url,
    validate_remote_id,
)

SUBSONIC_API_VERSION = "1.16.1"
SUBSONIC_CLIENT = "sonit"


def _first_env(env: Mapping[str, str], *keys: str) -> str:
    for key in keys:
        value = env.get(key, "").strip()
        if value:
            return value
    return ""


def _normalize_base_url(url: str) -> str:
    cleaned = url.strip().rstrip("/")
    if cleaned.endswith("/rest"):
        cleaned = cleaned[: -len("/rest")]
    parts = urllib.parse.urlsplit(cleaned)
    if parts.scheme not in {"http", "https"} or not parts.netloc:
        raise ValueError(f"invalid Subsonic server URL: {url!r}")
    return cleaned


def _normalize_song(song: dict) -> dict:
    return {
        "id": str(song.get("id", "")),
        "title": str(song.get("title", "")),
        "artist": str(song.get("artist", "")),
        "album": str(song.get("album", "")),
        "duration": int(song.get("duration") or 0),
    }


class SubsonicProvider(Provider):
    """Connects to any Subsonic / OpenSubsonic server (e.g. Navidrome)."""

    name = "subsonic"

    def __init__(self, env: Mapping[str, str] | None = None) -> None:
        source = os.environ if env is None else env
        raw_url = _first_env(source, "SONIT_SUBSONIC_URL", "SONIT_NAVIDROME_URL")
        if not raw_url:
            raise ValueError("SONIT_SUBSONIC_URL (or SONIT_NAVIDROME_URL) is required")

        self.base_url = _normalize_base_url(raw_url)
        self.username = _first_env(source, "SONIT_SUBSONIC_USER", "SONIT_NAVIDROME_USER")
        if not self.username:
            raise ValueError("SONIT_SUBSONIC_USER (or SONIT_NAVIDROME_USER) is required")

        self._password = _first_env(
            source, "SONIT_SUBSONIC_PASSWORD", "SONIT_NAVIDROME_PASSWORD"
        )
        self._token = _first_env(source, "SONIT_SUBSONIC_TOKEN")
        self._salt = _first_env(source, "SONIT_SUBSONIC_SALT")
        self._legacy_auth = (
            source.get("SONIT_SUBSONIC_LEGACY_AUTH", "").strip().lower()
            in {"1", "true", "yes"}
        )

        if not self._password and not (self._token and self._salt):
            raise ValueError(
                "SONIT_SUBSONIC_PASSWORD (or SONIT_SUBSONIC_TOKEN + SONIT_SUBSONIC_SALT) is required"
            )

        self.stream_format = _first_env(source, "SONIT_SUBSONIC_FORMAT")
        self.max_bitrate = _first_env(source, "SONIT_SUBSONIC_BITRATE")
        self.timeout = parse_timeout(source)
        self._ssl_context = build_ssl_context(source)

        self._cache_lock = threading.Lock()
        self._titles: dict[str, str] = {}

    def summary(self) -> str:
        return f"subsonic server {self.base_url} (user: {self.username})"

    def _auth_params(self) -> dict[str, str]:
        params = {
            "u": self.username,
            "v": SUBSONIC_API_VERSION,
            "c": SUBSONIC_CLIENT,
            "f": "json",
        }
        if self._password:
            if self._legacy_auth:
                params["p"] = "enc:" + self._password.encode("utf-8").hex()
            else:
                salt = secrets.token_hex(8)
                token = hashlib.md5(
                    (self._password + salt).encode("utf-8")
                ).hexdigest()
                params["t"] = token
                params["s"] = salt
        else:
            params["t"] = self._token
            params["s"] = self._salt
        return params

    def _call(self, endpoint: str, extra_params: dict[str, str | int] | None = None) -> dict:
        params: dict[str, str | int] = self._auth_params()
        if extra_params:
            params.update(extra_params)

        url = f"{self.base_url}/rest/{endpoint}?{urllib.parse.urlencode(params)}"
        request = urllib.request.Request(
            url,
            headers={"Accept": "application/json", "User-Agent": "SONIT/0.1"},
        )
        try:
            with urllib.request.urlopen(
                request, timeout=self.timeout, context=self._ssl_context
            ) as response:
                body = response.read().decode("utf-8")
        except urllib.error.HTTPError as error:
            raise RuntimeError(
                f"Subsonic HTTP {error.code} on {endpoint}"
            ) from None
        except urllib.error.URLError as error:
            reason = redact_url(str(error.reason))
            raise RuntimeError(f"Subsonic connection error: {reason}") from None
        except TimeoutError:
            raise RuntimeError(f"Subsonic request timed out on {endpoint}") from None

        try:
            payload = json.loads(body)
        except json.JSONDecodeError as error:
            raise RuntimeError(f"Subsonic returned invalid JSON: {error}") from None

        envelope = payload.get("subsonic-response")
        if not isinstance(envelope, dict):
            raise RuntimeError("unexpected Subsonic response shape")

        if envelope.get("status") != "ok":
            err = envelope.get("error") or {}
            message = err.get("message") or "request failed"
            code = err.get("code")
            detail = f"{message} (code {code})" if code is not None else str(message)
            raise RuntimeError(f"Subsonic error: {detail}")

        return envelope

    def _remember_tracks(self, tracks: list[dict]) -> None:
        with self._cache_lock:
            if len(self._titles) > 4096:
                self._titles.clear()
            for track in tracks:
                track_id = track.get("id")
                title = track.get("title")
                if track_id and title:
                    self._titles[track_id] = title

    def ping(self) -> dict:
        data = self._call("ping.view")
        return {
            "pong": True,
            "provider": self.name,
            "server": self.base_url,
            "api_version": str(data.get("version", "")),
            "server_version": str(data.get("serverVersion", "")),
            "server_type": str(data.get("type", "")),
        }

    def search(self, query: str, limit: int = 50) -> list[dict]:
        bounded = clamp_limit(limit)
        cleaned = query.strip()

        songs: list[dict] = []
        if cleaned:
            data = self._call(
                "search3.view",
                {
                    "query": cleaned,
                    "songCount": bounded,
                    "artistCount": 0,
                    "albumCount": 0,
                },
            )
            result = data.get("searchResult3") or {}
            songs = result.get("song") or []
        else:
            # Navidrome/OpenSubsonic support empty search3; fall back to
            # getRandomSongs for servers that return no songs for "".
            try:
                data = self._call(
                    "search3.view",
                    {
                        "query": "",
                        "songCount": bounded,
                        "artistCount": 0,
                        "albumCount": 0,
                    },
                )
                result = data.get("searchResult3") or {}
                songs = result.get("song") or []
            except RuntimeError:
                songs = []

            if not songs:
                data = self._call("getRandomSongs.view", {"size": bounded})
                random_songs = data.get("randomSongs") or {}
                songs = random_songs.get("song") or []

        tracks = [_normalize_song(song) for song in songs if song.get("id")]
        self._remember_tracks(tracks)
        return tracks[:bounded]

    def playlists(self) -> list[dict]:
        data = self._call("getPlaylists.view")
        wrapper = data.get("playlists") or {}
        items = wrapper.get("playlist") or []
        return [
            {
                "id": str(item.get("id", "")),
                "name": str(item.get("name", "")),
                "track_count": int(item.get("songCount") or 0),
            }
            for item in items
            if item.get("id")
        ]

    def playlist_tracks(self, playlist_id: str, limit: int = 200) -> list[dict]:
        clean_id = validate_remote_id(playlist_id, "playlist_id")
        bounded = clamp_limit(limit, default=200)
        data = self._call("getPlaylist.view", {"id": clean_id})
        playlist = data.get("playlist") or {}
        entries = playlist.get("entry") or []
        tracks = [_normalize_song(song) for song in entries if song.get("id")]
        self._remember_tracks(tracks)
        return tracks[:bounded]

    def resolve(self, track_id: str) -> dict:
        clean_id = validate_remote_id(track_id, "track_id")

        with self._cache_lock:
            title = self._titles.get(clean_id, "")

        if not title:
            try:
                data = self._call("getSong.view", {"id": clean_id})
                song = data.get("song") or {}
                title = str(song.get("title", ""))
                if title:
                    with self._cache_lock:
                        self._titles[clean_id] = title
            except RuntimeError:
                title = clean_id

        params: dict[str, str] = self._auth_params()
        params.pop("f", None)
        params["id"] = clean_id
        if self.stream_format:
            params["format"] = self.stream_format
        if self.max_bitrate:
            params["maxBitRate"] = self.max_bitrate

        stream_url = (
            f"{self.base_url}/rest/stream.view?{urllib.parse.urlencode(params)}"
        )
        return {"url": stream_url, "title": title or clean_id}

