"""Exercise Ember's bundled executable with Terminal's no-argument launch."""
import fcntl
import os
import pty
import select
import struct
import subprocess
import sys
import termios
import time


def check(binary, height):
    master, slave = pty.openpty()
    try:
        fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack("HHHH", height, 120, 0, 0))
        with subprocess.Popen([binary], stdin=slave, stdout=slave, stderr=slave,
                              env=dict(os.environ, TERM="xterm-256color")) as proc:
            try:
                frame = bytearray()
                deadline = time.monotonic() + 15
                while b"\x1b[?2026l" not in frame:
                    timeout = deadline - time.monotonic()
                    assert timeout > 0 and select.select([master], [], [], timeout)[0], frame
                    frame.extend(os.read(master, 65536))
                for title in (b"CPU", b"GPU", b"MEMORY", b"SYSTEM", b"FAN", b"DISK", b"SMART", b"NETWORK"):
                    assert title in frame, (title, frame)
                assert frame.count(b"\n") < height and b"clipped" not in frame, frame
                os.write(master, b"q")
                assert proc.wait(timeout=5) == 0
            finally:
                if proc.poll() is None:
                    proc.kill()
    finally:
        os.close(master)
        os.close(slave)


for rows in (30, 32):
    check(sys.argv[1], rows)
    print(f"120x{rows} launch passed")
