"""Jellyfin REST API audio streaming provider."""

from __future__ import annotations

import json
import os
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

CLIENT_AUTH_PREFIX = (
    'MediaBrowser Client="SONIT", Device="SONIT", '
    'DeviceId="sonit-hybrid", Version="0.1.0"'
)


def _normalize_base_url(url: str) -> str:
    cleaned = url.strip().rstrip("/")
    parts = urllib.parse.urlsplit(cleaned)
    if parts.scheme not in {"http", "https"} or not parts.netloc:
        raise ValueError(f"invalid Jellyfin server URL: {url!r}")
    return cleaned


def _normalize_item(item: dict) -> dict:
    artists = item.get("Artists") or []
    if isinstance(artists, list) and artists:
        artist = ", ".join(str(name) for name in artists if name)
    else:
        artist = str(item.get("AlbumArtist", "") or "")
    ticks = item.get("RunTimeTicks") or 0
    try:
        duration = int(int(ticks) // 10_000_000)
    except (TypeError, ValueError):
        duration = 0
    return {
        "id": str(item.get("Id", "")),
        "title": str(item.get("Name", "")),
        "artist": artist,
        "album": str(item.get("Album", "") or ""),
        "duration": max(0, duration),
    }


class JellyfinProvider(Provider):
    """Connects to a self-hosted Jellyfin server for ad-free audio streaming."""

    name = "jellyfin"

    def __init__(self, env: Mapping[str, str] | None = None) -> None:
        source = os.environ if env is None else env
        raw_url = source.get("SONIT_JELLYFIN_URL", "").strip()
        if not raw_url:
            raise ValueError("SONIT_JELLYFIN_URL is required")

        self.base_url = _normalize_base_url(raw_url)
        self._api_key = (
            source.get("SONIT_JELLYFIN_API_KEY", "").strip()
            or source.get("SONIT_JELLYFIN_TOKEN", "").strip()
        )
        self._user_id = source.get("SONIT_JELLYFIN_USER_ID", "").strip()
        self._username = source.get("SONIT_JELLYFIN_USER", "").strip()
        self._password = source.get("SONIT_JELLYFIN_PASSWORD", "")
        self._has_password_auth = bool(self._username) and (
            "SONIT_JELLYFIN_PASSWORD" in source
        )

        if not self._api_key and not self._has_password_auth:
            raise ValueError(
                "SONIT_JELLYFIN_API_KEY (or SONIT_JELLYFIN_USER + SONIT_JELLYFIN_PASSWORD) is required"
            )

        self.container = source.get("SONIT_JELLYFIN_CONTAINER", "").strip()
        self.max_bitrate = source.get("SONIT_JELLYFIN_BITRATE", "").strip()
        self.timeout = parse_timeout(source)
        self._ssl_context = build_ssl_context(source)

        self._auth_lock = threading.Lock()
        self._cache_lock = threading.Lock()
        self._titles: dict[str, str] = {}

    def summary(self) -> str:
        return f"jellyfin server {self.base_url}"

    def _headers(self, token: str | None = None) -> dict[str, str]:
        auth = CLIENT_AUTH_PREFIX
        if token:
            auth = f'{auth}, Token="{token}"'
        headers = {
            "Accept": "application/json",
            "Authorization": auth,
            "User-Agent": "SONIT/0.1",
        }
        if token:
            headers["X-Emby-Token"] = token
        return headers

    def _request_json(
        self,
        path: str,
        *,
        params: dict[str, str | int] | None = None,
        method: str = "GET",
        body: dict | None = None,
        token: str | None = None,
    ) -> object:
        url = f"{self.base_url}{path}"
        if params:
            url = f"{url}?{urllib.parse.urlencode(params)}"

        headers = self._headers(token)
        data = None
        if body is not None:
            data = json.dumps(body).encode("utf-8")
            headers["Content-Type"] = "application/json"

        request = urllib.request.Request(url, data=data, headers=headers, method=method)
        try:
            with urllib.request.urlopen(
                request, timeout=self.timeout, context=self._ssl_context
            ) as response:
                raw = response.read().decode("utf-8")
        except urllib.error.HTTPError as error:
            raise RuntimeError(f"Jellyfin HTTP {error.code} on {path}") from None
        except urllib.error.URLError as error:
            reason = redact_url(str(error.reason))
            raise RuntimeError(f"Jellyfin connection error: {reason}") from None
        except TimeoutError:
            raise RuntimeError(f"Jellyfin request timed out on {path}") from None

        if not raw.strip():
            return {}
        try:
            return json.loads(raw)
        except json.JSONDecodeError as error:
            raise RuntimeError(f"Jellyfin returned invalid JSON: {error}") from None

    def _ensure_auth(self) -> tuple[str, str]:
        with self._auth_lock:
            if self._api_key and self._user_id:
                return self._api_key, self._user_id

            if not self._api_key:
                response = self._request_json(
                    "/Users/AuthenticateByName",
                    method="POST",
                    body={"Username": self._username, "Pw": self._password},
                )
                if not isinstance(response, dict):
                    raise RuntimeError("unexpected Jellyfin authentication response")
                token = str(response.get("AccessToken", "")).strip()
                user = response.get("User") or {}
                user_id = str(user.get("Id", "")).strip()
                if not token or not user_id:
                    raise RuntimeError("Jellyfin authentication did not return a token and user id")
                self._api_key = token
                self._user_id = user_id
                return self._api_key, self._user_id

            # API key or user access token is set, but user_id is not yet known.
            try:
                me = self._request_json("/Users/Me", token=self._api_key)
                if isinstance(me, dict) and me.get("Id"):
                    self._user_id = str(me["Id"])
                    return self._api_key, self._user_id
            except RuntimeError:
                pass

            users = self._request_json("/Users", token=self._api_key)
            if isinstance(users, list) and users:
                chosen = None
                if self._username:
                    lowered = self._username.lower()
                    for user in users:
                        if str(user.get("Name", "")).lower() == lowered:
                            chosen = user
                            break
                if chosen is None:
                    chosen = users[0]
                if chosen.get("Id"):
                    self._user_id = str(chosen["Id"])
                    return self._api_key, self._user_id

            raise RuntimeError(
                "could not determine Jellyfin user id; set SONIT_JELLYFIN_USER_ID"
            )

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
        public_info = self._request_json("/System/Info/Public")
        token, user_id = self._ensure_auth()
        # Verify the token works against a lightweight user endpoint.
        self._request_json(f"/Users/{urllib.parse.quote(user_id, safe='')}", token=token)
        info = public_info if isinstance(public_info, dict) else {}
        return {
            "pong": True,
            "provider": self.name,
            "server": self.base_url,
            "server_name": str(info.get("ServerName", "")),
            "version": str(info.get("Version", "")),
            "user_id": user_id,
        }

    def search(self, query: str, limit: int = 50) -> list[dict]:
        token, user_id = self._ensure_auth()
        bounded = clamp_limit(limit)
        params: dict[str, str | int] = {
            "IncludeItemTypes": "Audio",
            "Recursive": "true",
            "Limit": bounded,
            "SortBy": "SortName",
            "SortOrder": "Ascending",
        }
        cleaned = query.strip()
        if cleaned:
            params["SearchTerm"] = cleaned

        payload = self._request_json(
            f"/Users/{urllib.parse.quote(user_id, safe='')}/Items",
            params=params,
            token=token,
        )
        items = payload.get("Items", []) if isinstance(payload, dict) else []
        tracks = [_normalize_item(item) for item in items if item.get("Id")]
        self._remember_tracks(tracks)
        return tracks[:bounded]

    def playlists(self) -> list[dict]:
        token, user_id = self._ensure_auth()
        payload = self._request_json(
            f"/Users/{urllib.parse.quote(user_id, safe='')}/Items",
            params={
                "IncludeItemTypes": "Playlist",
                "Recursive": "true",
                "Fields": "ChildCount",
            },
            token=token,
        )
        items = payload.get("Items", []) if isinstance(payload, dict) else []
        return [
            {
                "id": str(item.get("Id", "")),
                "name": str(item.get("Name", "")),
                "track_count": int(item.get("ChildCount") or 0),
            }
            for item in items
            if item.get("Id")
        ]

    def playlist_tracks(self, playlist_id: str, limit: int = 200) -> list[dict]:
        clean_id = validate_remote_id(playlist_id, "playlist_id")
        token, user_id = self._ensure_auth()
        bounded = clamp_limit(limit, default=200)
        payload = self._request_json(
            f"/Playlists/{urllib.parse.quote(clean_id, safe='')}/Items",
            params={"UserId": user_id, "Limit": bounded},
            token=token,
        )
        items = payload.get("Items", []) if isinstance(payload, dict) else []
        tracks = [_normalize_item(item) for item in items if item.get("Id")]
        self._remember_tracks(tracks)
        return tracks[:bounded]

    def resolve(self, track_id: str) -> dict:
        clean_id = validate_remote_id(track_id, "track_id")
        token, user_id = self._ensure_auth()

        with self._cache_lock:
            title = self._titles.get(clean_id, "")

        quoted = urllib.parse.quote(clean_id, safe="")
        if self.container or self.max_bitrate:
            params: dict[str, str] = {
                "UserId": user_id,
                "DeviceId": "sonit-hybrid",
                "api_key": token,
            }
            if self.container:
                params["container"] = self.container
            if self.max_bitrate:
                params["maxStreamingBitrate"] = self.max_bitrate
            stream_url = (
                f"{self.base_url}/Audio/{quoted}/universal"
                f"?{urllib.parse.urlencode(params)}"
            )
        else:
            params = {"static": "true", "api_key": token}
            stream_url = (
                f"{self.base_url}/Audio/{quoted}/stream"
                f"?{urllib.parse.urlencode(params)}"
            )

        return {"url": stream_url, "title": title or clean_id}

