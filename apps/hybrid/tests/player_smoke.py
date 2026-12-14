#!/usr/bin/env python3
"""Headless playback test: play two generated tones through libmpv.

Uses ao=null so it needs no audio device. Exits non-zero if the queue does not
advance on EOF or the next track is never pre-fetched at 75%.
"""

from __future__ import annotations

import math
import os
import struct
import subprocess
import sys
import tempfile
import wave
from pathlib import Path


def write_tone(path: Path, frequency: float, seconds: float = 1.2,
               rate: int = 8000) -> None:
    frames = int(rate * seconds)
    with wave.open(str(path), "wb") as handle:
        handle.setnchannels(1)
        handle.setsampwidth(2)
        handle.setframerate(rate)
        data = bytearray()
        for index in range(frames):
            sample = int(0.2 * 32767 * math.sin(2 * math.pi * frequency * index / rate))
            data += struct.pack("<h", sample)
        handle.writeframes(data)


def main() -> int:
    if len(sys.argv) != 2:
        print("usage: player_smoke.py BINARY", file=sys.stderr)
        return 2

    binary = sys.argv[1]

    with tempfile.TemporaryDirectory(prefix="sonit-player-") as temporary:
        library = Path(temporary) / "library"
        library.mkdir()
        write_tone(library / "Tone One - Alpha.wav", 440.0, seconds=5.0)
        write_tone(library / "Tone Two - Beta.wav", 660.0, seconds=1.0)

        environment = dict(os.environ)
        environment["SONIT_PROVIDER"] = "local"
        environment["SONIT_LIBRARY"] = str(library)

        process = subprocess.run(
            [
                binary,
                "--query",
                "",
                "--ao",
                "null",
                "--speed",
                "1",
                "--timeout",
                "25",
            ],
            capture_output=True,
            text=True,
            env=environment,
            timeout=40,
        )

        sys.stdout.write(process.stdout)
        sys.stderr.write(process.stderr)

        if process.returncode != 0:
            print(f"player smoke failed (exit {process.returncode})", file=sys.stderr)
            return 1
        if process.stdout.count("[start]") < 2:
            print("player smoke failed: fewer than two tracks started", file=sys.stderr)
            return 1
        if "[prefetch]" not in process.stdout:
            print("player smoke failed: next track was never pre-fetched", file=sys.stderr)
            return 1
        if "[finished]" not in process.stdout:
            print("player smoke failed: queue never finished", file=sys.stderr)
            return 1

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
