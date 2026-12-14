"""Plug-in provider registry for the SONIT hybrid sidecar."""

from __future__ import annotations

import os
from collections.abc import Mapping

from .base import Provider
from .google_auth import GoogleAuthManager, default_token_path
from .jellyfin import JellyfinProvider
from .local import LocalProvider
from .mpris import MprisController, open_official_player
from .subsonic import SubsonicProvider
from .youtube_music import YouTubeMusicProvider

__all__ = [
    "GoogleAuthManager",
    "JellyfinProvider",
    "LocalProvider",
    "MprisController",
    "Provider",
    "SubsonicProvider",
    "YouTubeMusicProvider",
    "create_provider",
    "open_official_player",
]


def create_provider(env: Mapping[str, str] | None = None) -> Provider:
    """Instantiate a provider from environment variables.

    Selection order:
      1. Explicit SONIT_PROVIDER: 'local', 'subsonic'/'navidrome', 'jellyfin',
         'youtube_music'/'ytmusic'/'youtube', or 'auto'
      2. In 'auto' mode (default):
         - SubsonicProvider if SONIT_SUBSONIC_URL or SONIT_NAVIDROME_URL is set
         - JellyfinProvider if SONIT_JELLYFIN_URL is set
         - YouTubeMusicProvider if SONIT_GOOGLE_TOKENS is set (or default
           ~/.config/sonit/google_tokens.json exists and SONIT_LIBRARY is unset)
         - LocalProvider fallback (SONIT_LIBRARY or ~/Music)
    """
    source = os.environ if env is None else env
    mode = source.get("SONIT_PROVIDER", "auto").strip().lower() or "auto"

    if mode == "local":
        return LocalProvider(env=source)
    if mode in {"subsonic", "navidrome"}:
        return SubsonicProvider(env=source)
    if mode == "jellyfin":
        return JellyfinProvider(env=source)
    if mode in {"youtube_music", "ytmusic", "youtube"}:
        return YouTubeMusicProvider(env=source)
    if mode != "auto":
        raise ValueError(
            f"unknown SONIT_PROVIDER {mode!r}; expected one of: "
            "auto, local, subsonic, navidrome, jellyfin, youtube_music"
        )

    if source.get("SONIT_SUBSONIC_URL", "").strip() or source.get(
        "SONIT_NAVIDROME_URL", ""
    ).strip():
        return SubsonicProvider(env=source)
    if source.get("SONIT_JELLYFIN_URL", "").strip():
        return JellyfinProvider(env=source)
    if source.get("SONIT_GOOGLE_TOKENS", "").strip():
        if default_token_path(source).is_file():
            return YouTubeMusicProvider(env=source)
    elif (
        not source.get("SONIT_LIBRARY", "").strip()
        and default_token_path(source).is_file()
    ):
        return YouTubeMusicProvider(env=source)
    return LocalProvider(env=source)
