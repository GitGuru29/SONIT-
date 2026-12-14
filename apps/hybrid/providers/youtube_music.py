"""Official YouTube Data API v3 companion provider with Google OAuth 2.0.

Reads the signed-in user's Liked Songs, Playlists, and Music search results via
the official YouTube Data API v3 (youtube.readonly scope). Playback opens the
official YouTube Music web player / PWA (handoff mode) where the user's Google
account / Premium provides authorized playback, controlled via Linux MPRIS.
"""

from __future__ import annotations

import json
import os
import re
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
from .google_auth import GoogleAuthManager

DEFAULT_YOUTUBE_API_BASE = "https://www.googleapis.com/youtube/v3"
ISO_DURATION_RE = re.compile(
    r"^PT(?:(?P<hours>\d+)H)?(?:(?P<minutes>\d+)M)?(?:(?P<seconds>\d+)S)?$"
)


def parse_iso8601_duration(raw: str) -> int:
    """Convert ISO 8601 duration like 'PT3M42S' to whole seconds."""
    if not raw:
        return 0
    match = ISO_DURATION_RE.match(raw.strip())
    if not match:
        return 0
    hours = int(match.group("hours") or 0)
    minutes = int(match.group("minutes") or 0)
    seconds = int(match.group("seconds") or 0)
    return hours * 3600 + minutes * 60 + seconds


def clean_artist_name(channel_title: str) -> str:
    """Strip YouTube Music auto-generated ' - Topic' suffix from artist channels."""
    cleaned = channel_title.strip()
    if cleaned.endswith(" - Topic"):
        cleaned = cleaned[: -len(" - Topic")].strip()
    return cleaned


def official_music_url(video_id: str) -> str:
    return f"https://music.youtube.com/watch?v={urllib.parse.quote(video_id, safe='')}"


class YouTubeMusicProvider(Provider):
    """Google OAuth + YouTube Data API v3 companion provider."""

    name = "youtube_music"
    playback_mode = "handoff_mpris"

    def __init__(self, env: Mapping[str, str] | None = None) -> None:
        source = os.environ if env is None else env
        self._env = dict(source)
        self.api_base = (
            self._env.get("SONIT_YOUTUBE_API_BASE", "").strip().rstrip("/")
            or DEFAULT_YOUTUBE_API_BASE
        )
        self.timeout = parse_timeout(self._env)
        self._ssl_context = build_ssl_context(self._env)
        self.auth = GoogleAuthManager(env=self._env)

        self._cache_lock = threading.Lock()
        self._titles: dict[str, str] = {}

    def summary(self) -> str:
        account = self.auth.account_info()
        who = account.get("email") or account.get("name") or "signed-in Google user"
        return f"YouTube Data API v3 companion ({who})"

    def _api_get(self, path: str, params: dict[str, str | int]) -> dict:
        token = self.auth.get_access_token()
        return self._api_get_with_token(path, params, token, allow_retry=True)

    def _api_get_with_token(
        self,
        path: str,
        params: dict[str, str | int],
        token: str,
        *,
        allow_retry: bool,
    ) -> dict:
        url = f"{self.api_base}/{path.lstrip('/')}?{urllib.parse.urlencode(params)}"
        request = urllib.request.Request(
            url,
            headers={
                "Authorization": f"Bearer {token}",
                "Accept": "application/json",
                "User-Agent": "SONIT/0.1",
            },
        )
        try:
            with urllib.request.urlopen(
                request, timeout=self.timeout, context=self._ssl_context
            ) as response:
                body = response.read().decode("utf-8")
        except urllib.error.HTTPError as error:
            if error.code == 401 and allow_retry:
                fresh = self.auth.get_access_token(force_refresh=True)
                return self._api_get_with_token(
                    path, params, fresh, allow_retry=False
                )
            detail = ""
            try:
                err_data = json.loads(error.read().decode("utf-8"))
                detail = str((err_data.get("error") or {}).get("message", ""))
            except Exception:
                pass
            suffix = f": {detail}" if detail else ""
            raise RuntimeError(
                f"YouTube API HTTP {error.code} on {path}{suffix}"
            ) from None
        except urllib.error.URLError as error:
            raise RuntimeError(
                f"YouTube API connection error: {redact_url(str(error.reason))}"
            ) from None
        except TimeoutError:
            raise RuntimeError(f"YouTube API request timed out on {path}") from None

        try:
            payload = json.loads(body)
        except json.JSONDecodeError as error:
            raise RuntimeError(f"YouTube API returned invalid JSON: {error}") from None
        if not isinstance(payload, dict):
            raise RuntimeError("unexpected YouTube API response shape")
        return payload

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
        data = self._api_get("channels", {"part": "snippet", "mine": "true"})
        items = data.get("items") or []
        channel_title = ""
        if items and isinstance(items[0], dict):
            channel_title = str((items[0].get("snippet") or {}).get("title", ""))
        account = self.auth.account_info()
        display = account.get("email") or channel_title or account.get("name") or ""
        return {
            "pong": True,
            "provider": self.name,
            "playback_mode": self.playback_mode,
            "authenticated": True,
            "account": display,
            "channel": channel_title,
        }

    def liked_songs(self, limit: int = 50) -> list[dict]:
        bounded = clamp_limit(limit, default=50, maximum=200)
        tracks: list[dict] = []
        page_token: str | None = None

        while len(tracks) < bounded:
            page_size = min(50, bounded - len(tracks))
            params: dict[str, str | int] = {
                "part": "snippet,contentDetails",
                "myRating": "like",
                "maxResults": page_size,
            }
            if page_token:
                params["pageToken"] = page_token
            data = self._api_get("videos", params)
            for item in data.get("items") or []:
                video_id = str(item.get("id", "")).strip()
                if not video_id:
                    continue
                snippet = item.get("snippet") or {}
                details = item.get("contentDetails") or {}
                tracks.append(
                    {
                        "id": video_id,
                        "title": str(snippet.get("title", "")),
                        "artist": clean_artist_name(
                            str(snippet.get("channelTitle", ""))
                        ),
                        "album": "Liked Songs",
                        "duration": parse_iso8601_duration(
                            str(details.get("duration", ""))
                        ),
                        "url": official_music_url(video_id),
                    }
                )
            page_token = data.get("nextPageToken")
            if not page_token:
                break

        self._remember_tracks(tracks)
        return tracks[:bounded]

    def search(self, query: str, limit: int = 50) -> list[dict]:
        bounded = clamp_limit(limit, default=50, maximum=200)
        cleaned = query.strip()
        if not cleaned:
            # Default startup view shows the signed-in user's Liked Songs.
            return self.liked_songs(limit=bounded)

        data = self._api_get(
            "search",
            {
                "part": "snippet",
                "type": "video",
                "videoCategoryId": "10",  # Music category
                "q": cleaned,
                "maxResults": min(50, bounded),
            },
        )
        tracks: list[dict] = []
        for item in data.get("items") or []:
            id_obj = item.get("id") or {}
            video_id = (
                str(id_obj.get("videoId", "")).strip()
                if isinstance(id_obj, dict)
                else str(id_obj).strip()
            )
            if not video_id:
                continue
            snippet = item.get("snippet") or {}
            tracks.append(
                {
                    "id": video_id,
                    "title": str(snippet.get("title", "")),
                    "artist": clean_artist_name(str(snippet.get("channelTitle", ""))),
                    "album": "YouTube Music",
                    "duration": 0,
                    "url": official_music_url(video_id),
                }
            )
        self._remember_tracks(tracks)
        return tracks[:bounded]

    def playlists(self) -> list[dict]:
        result: list[dict] = [
            {"id": "LL", "name": "Liked Songs", "track_count": 0}
        ]
        data = self._api_get(
            "playlists",
            {
                "part": "snippet,contentDetails",
                "mine": "true",
                "maxResults": 50,
            },
        )
        for item in data.get("items") or []:
            playlist_id = str(item.get("id", "")).strip()
            if not playlist_id:
                continue
            snippet = item.get("snippet") or {}
            details = item.get("contentDetails") or {}
            result.append(
                {
                    "id": playlist_id,
                    "name": str(snippet.get("title", "")),
                    "track_count": int(details.get("itemCount") or 0),
                }
            )
        return result

    def playlist_tracks(self, playlist_id: str, limit: int = 200) -> list[dict]:
        clean_id = validate_remote_id(playlist_id, "playlist_id")
        bounded = clamp_limit(limit, default=200, maximum=200)
        if clean_id == "LL":
            return self.liked_songs(limit=bounded)

        tracks: list[dict] = []
        page_token: str | None = None
        while len(tracks) < bounded:
            page_size = min(50, bounded - len(tracks))
            params: dict[str, str | int] = {
                "part": "snippet,contentDetails",
                "playlistId": clean_id,
                "maxResults": page_size,
            }
            if page_token:
                params["pageToken"] = page_token
            data = self._api_get("playlistItems", params)
            for item in data.get("items") or []:
                snippet = item.get("snippet") or {}
                resource = snippet.get("resourceId") or {}
                details = item.get("contentDetails") or {}
                video_id = str(
                    resource.get("videoId") or details.get("videoId") or ""
                ).strip()
                if not video_id:
                    continue
                artist = clean_artist_name(
                    str(
                        snippet.get("videoOwnerChannelTitle")
                        or snippet.get("channelTitle")
                        or ""
                    )
                )
                tracks.append(
                    {
                        "id": video_id,
                        "title": str(snippet.get("title", "")),
                        "artist": artist,
                        "album": "",
                        "duration": 0,
                        "url": official_music_url(video_id),
                    }
                )
            page_token = data.get("nextPageToken")
            if not page_token:
                break

        self._remember_tracks(tracks)
        return tracks[:bounded]

    def resolve(self, track_id: str) -> dict:
        clean_id = validate_remote_id(track_id, "track_id")
        with self._cache_lock:
            title = self._titles.get(clean_id, "")
        return {
            "mode": "handoff",
            "url": official_music_url(clean_id),
            "title": title or clean_id,
        }

