"""Exercise the real SONIT entry point with an isolated pseudo-terminal."""
import os
import pty
import re
import select
import signal
import subprocess
import sys
import termios
import time


def read_until(master, suffix):
    data = b""
    deadline = time.monotonic() + 3
    while not data.endswith(suffix):
        remaining = deadline - time.monotonic()
        assert remaining > 0 and select.select([master], [], [], remaining)[0], data
        data += os.read(master, 4096)
    return data


def exercise(action):
    master, slave = pty.openpty()
    termios.tcsetwinsize(slave, (24, 80))
    original = termios.tcgetattr(slave)
    output = os.open(os.ttyname(slave), os.O_RDONLY) if action == "failure" else slave
    env = dict(os.environ, TERM="vt100" if action == "keyboard_only" else "xterm",
               COLORTERM="truecolor", NO_COLOR="" if action == "theme" else "1")
    if action == "indexed":
        env.update(TERM="xterm-256color", COLORTERM="", NO_COLOR="")
    try:
        args = [sys.argv[1]]
        if action in ("demo", "probe_ok", "probe_error", "plain"):
            args.append("--demo")
        if action == "plain":
            args.append("--plain")
        with subprocess.Popen(args, stdin=slave, stdout=output,
                              stderr=subprocess.PIPE, env=env) as child:
            try:
                if action == "failure":
                    assert child.wait(timeout=3) == 1
                    assert b"open terminal screen" in child.stderr.read()
                else:
                    frame = read_until(master, b"Ctrl+C to exit")
                    assert b"SONIT" in frame and b"\x1b[24;1H" in frame
                    mouse_modes = b"\x1b[?1006h\x1b[?1000h"
                    assert (mouse_modes in frame) == (action != "keyboard_only")
                    query = re.search(rb"\x1b_Ga=q,t=d,f=24,s=1,v=1,i=([0-9]+);AAAA\x1b\\", frame)
                    assert bool(query) == (action not in ("keyboard_only", "plain"))
                    if action in ("probe_ok", "probe_error", "plain"):
                        assert "▄████▄".encode() in frame
                        if query:
                            status = b"OK" if action == "probe_ok" else b"EINVAL:unsupported"
                            os.write(master, b"\x1b_Gi=" + query[1] + b";" + status + b"\x1b\\")
                        os.write(master, b" ")
                        assert b"[Space] Pause" in read_until(master, b"\x1b[0m")
                    if action in ("mouse", "keyboard_only"):
                        # Wheel, release, middle button and just outside the footer.
                        os.write(master, b"\x1b[<64;1;24M\x1b[<0;1;24m\x1b[<1;1;24M\x1b[<0;15;24M")
                        if action == "keyboard_only":
                            os.write(master, b"\x1b[<0;1;24M")
                        termios.tcsetwinsize(slave, (18, 8))
                        child.send_signal(signal.SIGWINCH)
                        read_until(master, b"Ctrl+C t")
                    if action == "demo":
                        assert b"Midnight Architecture" in frame and b"0:00 / 4:38" in frame
                        os.write(master, b" ")
                        assert b"[Space] Pause" in read_until(master, b"\x1b[0m")
                        assert read_until(master, b"1") == b"\x1b[6;20H1"
                        termios.tcsetwinsize(slave, (5, 32))
                        child.send_signal(signal.SIGWINCH)
                        assert b"[Space] Pause" in read_until(master, b"Ctrl+C to exit")
                        os.write(master, b"\x1b[<0;1;2M")
                        assert b"[Space] Play" in read_until(master, b" ")
                    if action == "resize":
                        termios.tcsetwinsize(slave, (1, 3))
                        child.send_signal(signal.SIGWINCH)
                        assert read_until(master, b"SON\x1b[0m").count(b"\x1b[2J") == 1
                        child.send_signal(signal.SIGWINCH)
                        assert not select.select([master], [], [], 0.1)[0]
                        termios.tcsetwinsize(slave, (0, 0))
                        child.send_signal(signal.SIGWINCH)
                        assert not select.select([master], [], [], 0.1)[0]
                        termios.tcsetwinsize(slave, (40, 100))
                        child.send_signal(signal.SIGWINCH)
                        assert b"\x1b[40;1H" in read_until(master, b"Ctrl+C to exit")
                    assert not termios.tcgetattr(slave)[3] & termios.ICANON
                    if action == "suspend":
                        child.send_signal(signal.SIGTSTP)
                        deadline = time.monotonic() + 3
                        while not os.waitpid(child.pid, os.WUNTRACED | os.WNOHANG)[0]:
                            assert time.monotonic() < deadline
                            time.sleep(0.01)
                        assert termios.tcgetattr(slave) == original
                        child.send_signal(signal.SIGCONT)
                    if action in ("focus", "theme", "indexed"):
                        heading = b"\x1b[0;1;38;2;205;214;244mSONIT"
                        assert (heading in frame) == (action == "theme")
                        focus = b"\x1b[0;1;38;2;249;226;175m" if action == "theme" else b"\x1b[1m"
                        if action == "indexed":
                            assert b"\x1b[0;1;38;5;189mSONIT" in frame
                            focus = b"\x1b[0;1;38;5;223m"
                        os.write(master, b"\t")
                        assert read_until(master, b"\x1b[0m") == b"\x1b[24;1H" + focus + b"Ctrl+C to exit\x1b[0m"
                        os.write(master, b"\r")
                    elif action == "mouse":
                        # The old target is gone. The last visible footer cell is active.
                        os.write(master, b"\x1b[<0;1;24M\x1b[<0;9;18M")
                        assert not select.select([master], [], [], 0.1)[0]
                        os.write(master, b"\x1b[<0;8;18M")
                    elif action in ("quit", "keyboard_only", "demo"):
                        os.write(master, b"\x03")
                    else:
                        child.terminate()
                    assert child.wait(timeout=3) == 0
                    cleanup = read_until(master, b"\x1b[?1049l")
                    assert (b"\x1b[?1000l\x1b[?1006l" in cleanup) == (action != "keyboard_only")
                assert termios.tcgetattr(slave) == original
            finally:
                if child.poll() is None:
                    child.kill()
    finally:
        if output != slave:
            os.close(output)
        os.close(slave)
        os.close(master)


for scenario in ("quit", "terminate", "suspend", "failure", "resize", "mouse", "keyboard_only", "focus", "theme", "indexed", "demo", "probe_ok", "probe_error", "plain"):
    exercise(scenario)
