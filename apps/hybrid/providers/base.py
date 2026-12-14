"""Base types and shared HTTP helpers for SONIT hybrid providers."""

from __future__ import annotations

import os
import re
import ssl
from abc import ABC, abstractmethod
from collections.abc import Mapping
from urllib.parse import urlsplit, urlunsplit, parse_qsl, urlencode

SENSITIVE_QUERY_KEYS = frozenset({"t", "s", "p", "api_key", "token", "password"})


def redact_url(text: str) -> str:
    """Mask sensitive query parameters in URLs embedded in diagnostic strings."""

    def _scrub(match: re.Match[str]) -> str:
        raw = match.group(0)
        parts = urlsplit(raw)
        if not parts.query:
            return raw
        cleaned = [
            (key, "REDACTED" if key.lower() in SENSITIVE_QUERY_KEYS else value)
            for key, value in parse_qsl(parts.query, keep_blank_values=True)
        ]
        return urlunsplit(
            (parts.scheme, parts.netloc, parts.path, urlencode(cleaned), parts.fragment)
        )

    return re.sub(r"https?://[^\s'\"<>]+", _scrub, text)


def parse_timeout(env: Mapping[str, str] | None = None, default: float = 15.0) -> float:
    source = os.environ if env is None else env
    raw = source.get("SONIT_HTTP_TIMEOUT", "").strip()
    if not raw:
        return default
    try:
        value = float(raw)
    except ValueError:
        return default
    return max(1.0, min(value, 120.0))


def build_ssl_context(env: Mapping[str, str] | None = None) -> ssl.SSLContext | None:
    source = os.environ if env is None else env
    insecure = source.get("SONIT_INSECURE_TLS", "").strip().lower()
    if insecure in {"1", "true", "yes"}:
        context = ssl.create_default_context()
        context.check_hostname = False
        context.verify_mode = ssl.CERT_NONE
        return context
    return None


def validate_remote_id(value: object, kind: str = "id") -> str:
    """Validate a remote provider identifier (rejecting empty or path-unsafe values)."""
    if not isinstance(value, str) or not value.strip():
        raise ValueError(f"{kind} must be a non-empty string")
    cleaned = value.strip()
    if any(ord(ch) < 32 or ch in "/\\?#\r\n" for ch in cleaned) or ".." in cleaned:
        raise ValueError(f"invalid {kind}: {cleaned!r}")
    return cleaned


def clamp_limit(raw: object, default: int = 50, maximum: int = 200) -> int:
    try:
        value = int(raw)  # type: ignore[arg-type]
    except (TypeError, ValueError):
        value = default
    return max(1, min(value, maximum))


class Provider(ABC):
    """Abstract music provider behind the SONIT hybrid JSON sidecar."""

    name: str = "unknown"

    @abstractmethod
    def ping(self) -> dict:
        """Verify provider readiness and return status metadata."""

    @abstractmethod
    def search(self, query: str, limit: int = 50) -> list[dict]:
        """Search tracks (empty query returns a browsable default list)."""

    @abstractmethod
    def playlists(self) -> list[dict]:
        """Return available playlists."""

    @abstractmethod
    def playlist_tracks(self, playlist_id: str, limit: int = 200) -> list[dict]:
        """Return tracks belonging to a playlist."""

    @abstractmethod
    def resolve(self, track_id: str) -> dict:
        """Resolve a track id to a playable local path or HTTP(S) stream URL."""

