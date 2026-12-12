"""Exercise the real SONIT entry point with an isolated pseudo-terminal."""
import os
import pty
import select
import signal
import subprocess
import sys
import termios
import time


def exercise(action):
    master, slave = pty.openpty()
    original = termios.tcgetattr(slave)
    output = os.open(os.ttyname(slave), os.O_RDONLY) if action == "failure" else slave
    try:
        with subprocess.Popen([sys.argv[1]], stdin=slave, stdout=output,
                              stderr=subprocess.PIPE, env=dict(os.environ, TERM="xterm")) as child:
            try:
                if action == "failure":
                    assert child.wait(timeout=3) == 1
                    assert b"open terminal screen" in child.stderr.read()
                else:
                    assert select.select([master], [], [], 3)[0]
                    assert b"SONIT" in os.read(master, 1024)
                    assert not termios.tcgetattr(slave)[3] & termios.ICANON
                    if action == "suspend":
                        child.send_signal(signal.SIGTSTP)
                        deadline = time.monotonic() + 3
                        while not os.waitpid(child.pid, os.WUNTRACED | os.WNOHANG)[0]:
                            assert time.monotonic() < deadline
                            time.sleep(0.01)
                        assert termios.tcgetattr(slave) == original
                        child.send_signal(signal.SIGCONT)
                    if action == "quit":
                        os.write(master, b"\x03")
                    else:
                        child.terminate()
                    assert child.wait(timeout=3) == 0
                    assert b"\x1b[?1049l" in os.read(master, 4096)
                assert termios.tcgetattr(slave) == original
            finally:
                if child.poll() is None:
                    child.kill()
    finally:
        if output != slave:
            os.close(output)
        os.close(slave)
        os.close(master)


for scenario in ("quit", "terminate", "suspend", "failure"):
    exercise(scenario)
