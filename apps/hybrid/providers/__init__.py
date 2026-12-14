"""Plug-in provider registry for the SONIT hybrid sidecar."""

from __future__ import annotations

import os
from collections.abc import Mapping

from .base import Provider
from .jellyfin import JellyfinProvider
from .local import LocalProvider
from .subsonic import SubsonicProvider

__all__ = [
    "JellyfinProvider",
    "LocalProvider",
    "Provider",
    "SubsonicProvider",
    "create_provider",
]


def create_provider(env: Mapping[str, str] | None = None) -> Provider:
    """Instantiate a provider from environment variables.

    Selection order:
      1. Explicit SONIT_PROVIDER: 'local', 'subsonic' (or 'navidrome'), 'jellyfin', 'auto'
      2. In 'auto' mode (default):
         - SubsonicProvider if SONIT_SUBSONIC_URL or SONIT_NAVIDROME_URL is set
         - JellyfinProvider if SONIT_JELLYFIN_URL is set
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
    if mode != "auto":
        raise ValueError(
            f"unknown SONIT_PROVIDER {mode!r}; expected one of: auto, local, subsonic, navidrome, jellyfin"
        )

    if source.get("SONIT_SUBSONIC_URL", "").strip() or source.get(
        "SONIT_NAVIDROME_URL", ""
    ).strip():
        return SubsonicProvider(env=source)
    if source.get("SONIT_JELLYFIN_URL", "").strip():
        return JellyfinProvider(env=source)
    return LocalProvider(env=source)

