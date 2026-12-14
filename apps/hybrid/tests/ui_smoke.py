#!/usr/bin/env python3
"""Pseudo-terminal smoke test for the FTXUI front end.

Spawns hybrid-ui against a one-track temporary library, waits for the list to
paint, starts the track from the menu, and quits with ``q``. Uses ao=null so no
audio hardware is needed.
"""

from __future__ import annotations

import math
import os
import pty
import select
import signal
import struct
import subprocess
import sys
import tempfile
import termios
import time
import wave
from pathlib import Path


def write_tone(path: Path, frequency: float, seconds: float = 5.0,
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


def read_until(master: int, needles: list[bytes], timeout: float = 10.0) -> bytes:
    data = b""
    deadline = time.monotonic() + timeout
    while not all(needle in data for needle in needles):
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise AssertionError(
                f"timed out waiting for {needles!r}; last output: {data[-400:]!r}")
        readable = select.select([master], [], [], remaining)[0]
        if not readable:
            continue
        chunk = os.read(master, 65536)
        if not chunk:
            break
        data += chunk
    return data


def main() -> int:
    if len(sys.argv) != 4:
        print("usage: ui_smoke.py BINARY BACKEND PYTHON", file=sys.stderr)
        return 2

    binary, backend, python = sys.argv[1:4]

    with tempfile.TemporaryDirectory(prefix="sonit-ui-") as temporary:
        library = Path(temporary) / "library"
        library.mkdir()
        write_tone(library / "Tone One - Alpha.wav", 440.0)

        environment = dict(os.environ)
        environment["SONIT_PROVIDER"] = "local"
        environment["SONIT_LIBRARY"] = str(library)
        environment["TERM"] = "xterm-256color"
        environment["NO_COLOR"] = ""

        master, slave = pty.openpty()
        termios.tcsetwinsize(slave, (30, 100))

        process = subprocess.Popen(
            [binary, backend, "--python", python, "--ao", "null", "--speed", "1"],
            stdin=slave,
            stdout=slave,
            stderr=subprocess.PIPE,
            env=environment,
        )
        os.close(slave)

        try:
            read_until(master, [b"SONIT", b"Alpha"])
            os.write(master, b"\r")  # start the selected entry
            read_until(master, [b"Playing"])
            os.write(master, b"q")
            # Keep draining until the child closes the pty, or its final
            # screen-restore writes could block on a full buffer.
            deadline = time.monotonic() + 10
            while process.poll() is None and time.monotonic() < deadline:
                if select.select([master], [], [], 0.1)[0]:
                    try:
                        if not os.read(master, 65536):
                            break
                    except OSError:
                        break
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired as error:
                raise AssertionError("hybrid-ui did not exit after q") from error
        except Exception:
            process.send_signal(signal.SIGKILL)
            process.wait(timeout=5)
            raise
        finally:
            os.close(master)

        stderr = process.stderr.read().decode(errors="replace")
        sys.stderr.write(stderr)
        if process.returncode != 0:
            print(f"ui smoke failed (exit {process.returncode})", file=sys.stderr)
            return 1
        if "Traceback" in stderr or "hybrid-ui:" in stderr:
            print("ui smoke failed: unhandled error", file=sys.stderr)
            return 1

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
