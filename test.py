"""Interactive smoke test. Run python3 test.py after building cachy-pulse."""
import os
from pathlib import Path
import pty
import select
import signal
import subprocess
import termios
import time


def expect(fd, token, key=b""):
    if key:
        os.write(fd, key)
    deadline = time.monotonic() + 4
    output = bytearray()
    while (remaining := deadline - time.monotonic()) > 0:
        if not select.select([fd], [], [], remaining)[0]:
            break
        output.extend(os.read(fd, 16384))
        if token in output:
            return
    raise AssertionError(f"Missing {token!r} after {key!r}: {output[-800:]!r}")


def main():
    master, slave = pty.openpty()
    termios.tcsetwinsize(slave, (24, 80))
    saved = termios.tcgetattr(slave)
    app = Path(__file__).resolve().with_name("cachy-pulse")
    proc = subprocess.Popen([app], stdin=slave, stdout=slave, stderr=slave)
    try:
        expect(master, b"CPU TEMP")
        assert not termios.tcgetattr(slave)[3] & termios.ICANON
        expect(master, b"sorted by CPU", b"p")
        expect(master, b"sorted by RSS", b"m")
        expect(master, b"CPU TEMP", b"p")
        expect(master, b"  2s ", b"-")
        expect(master, b"  1s ", b"+")
        expect(master, b"PAUSED", b" ")
        termios.tcsetwinsize(slave, (10, 48))
        proc.send_signal(signal.SIGWINCH)
        expect(master, b"Resize")
        termios.tcsetwinsize(slave, (36, 120))
        proc.send_signal(signal.SIGWINCH)
        expect(master, b"CPU TEMP")
        os.write(master, b"q")
        assert proc.wait(timeout=3) == 0
        assert termios.tcgetattr(slave) == saved
        print("PASS overview, process sorting, speed, pause, resize, quit, terminal restore")
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait()
        os.close(slave)
        os.close(master)


if __name__ == "__main__":
    main()
