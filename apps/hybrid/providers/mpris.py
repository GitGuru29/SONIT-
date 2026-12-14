"""Official browser/PWA handoff and Linux MPRIS (D-Bus) playback companion."""

from __future__ import annotations

import os
import shlex
import shutil
import subprocess
import urllib.parse
from collections.abc import Mapping

ALLOWED_HANDOFF_HOSTS = frozenset(
    {
        "music.youtube.com",
        "www.youtube.com",
        "youtube.com",
    }
)

PREFERRED_BROWSER_PLAYERS = (
    "youtube-music",
    "pear-desktop",
    "chromium",
    "chrome",
    "brave",
    "vivaldi",
    "edge",
    "firefox",
    "mozilla",
)

MPRIS_ACTIONS = {
    "play_pause": "play-pause",
    "play": "play",
    "pause": "pause",
    "next": "next",
    "previous": "previous",
}


def validate_handoff_url(url: str) -> str:
    """Only allow opening official YouTube / YouTube Music HTTPS URLs."""
    parsed = urllib.parse.urlsplit(url)
    if parsed.scheme != "https" or parsed.hostname not in ALLOWED_HANDOFF_HOSTS:
        raise ValueError(f"refusing to open non-official URL: {url!r}")
    return url


def open_official_player(
    url: str, env: Mapping[str, str] | None = None
) -> dict:
    """Open an official YouTube Music URL in the user's browser or PWA."""
    safe_url = validate_handoff_url(url)
    source = os.environ if env is None else env

    custom = source.get("SONIT_OPEN_CMD", "").strip()
    if custom:
        command = [*shlex.split(custom), safe_url]
    else:
        opener = shutil.which("xdg-open")
        if not opener:
            raise RuntimeError(
                "xdg-open not found; set SONIT_OPEN_CMD to your browser command"
            )
        command = [opener, safe_url]

    subprocess.Popen(
        command,
        stdin=subprocess.DEVNULL,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
        start_new_session=True,
    )
    return {"opened": True, "url": safe_url}


class MprisController:
    """Controls and queries an active Linux MPRIS media player via playerctl."""

    def __init__(self, env: Mapping[str, str] | None = None) -> None:
        self._env = dict(os.environ if env is None else env)
        self._preferred = self._env.get("SONIT_MPRIS_PLAYER", "").strip()

    def _playerctl_path(self) -> str | None:
        return shutil.which("playerctl", path=self._env.get("PATH"))

    def _run_playerctl(self, args: list[str], timeout: float = 2.5) -> tuple[int, str]:
        binary = self._playerctl_path()
        if not binary:
            return 127, "playerctl not installed"
        try:
            proc = subprocess.run(
                [binary, *args],
                capture_output=True,
                text=True,
                env=self._env,
                timeout=timeout,
            )
            return proc.returncode, proc.stdout.strip()
        except subprocess.TimeoutExpired:
            return 124, ""
        except OSError as error:
            return 1, str(error)

    def _select_player(self) -> str | None:
        if self._preferred:
            return self._preferred

        code, output = self._run_playerctl(["--list-all"])
        if code != 0 or not output:
            return None

        players = [line.strip() for line in output.splitlines() if line.strip()]
        if not players:
            return None

        for needle in PREFERRED_BROWSER_PLAYERS:
            for candidate in players:
                if needle in candidate.lower():
                    return candidate
        return players[0]

    def status(self) -> dict:
        player = self._select_player()
        if not player:
            return {
                "available": bool(self._playerctl_path()),
                "active": False,
                "player": "",
                "status": "Inactive",
                "title": "",
                "artist": "",
                "position": 0.0,
                "duration": 0.0,
            }

        fmt = "{{status}}\t{{title}}\t{{artist}}\t{{position}}\t{{mpris:length}}"
        code, output = self._run_playerctl(
            ["--player", player, "metadata", "--format", fmt]
        )
        if code != 0 or not output:
            return {
                "available": True,
                "active": False,
                "player": player,
                "status": "Inactive",
                "title": "",
                "artist": "",
                "position": 0.0,
                "duration": 0.0,
            }

        parts = output.split("\t")
        while len(parts) < 5:
            parts.append("")

        state_str, title, artist, pos_raw, dur_raw = parts[:5]

        def _micros_to_seconds(raw: str) -> float:
            try:
                value = float(raw.strip())
                return max(0.0, value / 1_000_000.0)
            except ValueError:
                return 0.0

        return {
            "available": True,
            "active": True,
            "player": player,
            "status": state_str.strip() or "Stopped",
            "title": title.strip(),
            "artist": artist.strip(),
            "position": _micros_to_seconds(pos_raw),
            "duration": _micros_to_seconds(dur_raw),
        }

    def control(self, action: str) -> dict:
        mapped = MPRIS_ACTIONS.get(action)
        if not mapped:
            raise ValueError(
                f"unknown MPRIS action {action!r}; expected one of: {', '.join(sorted(MPRIS_ACTIONS))}"
            )
        player = self._select_player()
        if not player:
            raise RuntimeError(
                "no active browser/MPRIS media player found; open a track in YouTube Music first"
            )
        code, output = self._run_playerctl(["--player", player, mapped])
        if code != 0:
            raise RuntimeError(f"MPRIS command '{mapped}' failed for {player}")
        return {"ok": True, "player": player, "action": action, "output": output}

