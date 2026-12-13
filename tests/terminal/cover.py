"""Drive the Kitty handshake through SONIT's real terminal entry point."""
import base64
import os
from pathlib import Path
import pty
import re
import select
import signal
import subprocess
import sys
import termios
import time


def until(pattern):
    data = b""
    deadline = time.monotonic() + 3
    while not re.search(pattern, data, re.DOTALL):
        assert select.select([master], [], [], max(0, deadline - time.monotonic()))[0], data[-150:]
        data += os.read(master, 16384)
    return data


master, slave = pty.openpty()
termios.tcsetwinsize(slave, (24, 80))
end = re.escape(b"\x1b\\")
with subprocess.Popen([sys.argv[1], "--demo"], stdin=slave, stdout=slave, stderr=subprocess.PIPE,
                      env=dict(os.environ, TERM="xterm", NO_COLOR="1")) as child:
    try:
        initial = until(b"Ctrl\\+C to exit")
        probe = re.search(rb"a=q,[^;]*i=(\d+);", initial)[1]
        os.write(master, b"\x1b_Gi=" + probe + b";OK\x1b\\")
        upload = until(rb"m=0;[A-Za-z0-9+/=]+" + end)
        image = re.search(rb"a=t,[^;]*i=(\d+),", upload)[1]
        chunks = re.findall(rb"m=[01];([A-Za-z0-9+/=]+)" + end, upload)
        assert len(chunks) > 1 and all(len(chunk) <= 4096 for chunk in chunks)
        assert base64.b64decode(b"".join(chunks), validate=True) == Path(sys.argv[2]).read_bytes()
        os.write(master, b"\x1b_Gi=" + image + b";OK\x1b\\")
        placed = until(rb"a=p,[^;]+;" + end)
        assert b"i=" + image + b",p=1" in placed
        for rows, cols in [(6, 40), (30, 100), (26, 88)]:
            termios.tcsetwinsize(slave, (rows, cols))
            child.send_signal(signal.SIGWINCH)
            update = until(b"Ctrl\\+C to exit" if rows == 6 else rb"a=p,[^;]+;" + end)
            assert b"a=t," not in update and b"a=q," not in update
            assert b"\x1b[2J" not in update
            if rows == 6:
                assert b"d=i," in update
            else:
                assert b"i=" + image + b",p=1" in update
        os.write(master, b"\x03")
        cleanup = until(re.escape(b"\x1b[?1049l"))
        assert b"a=d,d=I,i=" + image + b"," in cleanup
        assert child.wait(timeout=3) == 0
    finally:
        if child.poll() is None:
            child.kill()
        os.close(master)
        os.close(slave)
