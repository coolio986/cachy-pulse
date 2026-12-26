"""Starts several copies of the window, with a home and runtime folder of their own. Usage: single-test.py, after make."""
import json, os, pathlib, signal, socket, subprocess, tempfile, time

tmp = pathlib.Path(tempfile.mkdtemp())
(tmp / "run").mkdir(mode=0o700)
env = dict(os.environ, HOME=str(tmp), XDG_CONFIG_HOME=str(tmp / "config"), XDG_RUNTIME_DIR=str(tmp / "run"), QT_QPA_PLATFORM="offscreen", CACHY_PULSE_PLUGINS="/nonexistent")
gui = str(pathlib.Path(__file__).resolve().with_name("cachy-pulse-gui"))
copies = []


def start():
    copies.append(subprocess.Popen([gui], env=env, stderr=subprocess.DEVNULL))
    return copies[-1]


def ask(line):
    end = time.monotonic() + 8
    while True:
        s = socket.socket(socket.AF_UNIX)
        s.settimeout(5)
        try:
            s.connect(str(tmp / "run/cachy-pulse.sock"))
            s.sendall(line)
            return s.recv(100)
        except (FileNotFoundError, ConnectionRefusedError):
            assert time.monotonic() < end, "nobody listens"
            time.sleep(0.1)
        finally:
            s.close()


def alive():
    return [p for p in copies if p.poll() is None]


def settle(seconds=12):  # Until one copy is left
    end = time.monotonic() + seconds
    while len(alive()) > 1 and time.monotonic() < end:
        time.sleep(0.1)
    time.sleep(0.5)
    assert len(alive()) == 1, f"{len(alive())} copies run"
    return alive()[0]


try:
    for _ in range(5):
        start()
    first = settle()                                       # Five at once leave one
    assert all(p.returncode == 0 for p in copies if p is not first)
    assert start().wait(10) == 0 and settle() is first     # A later start only shows it
    assert oct((tmp / "run/cachy-pulse.sock").stat().st_mode & 0o77) == "0o0"
    first.send_signal(signal.SIGKILL); first.wait()
    second = start()                                       # A crash does not lock anyone out
    assert ask(json.dumps({"version": pathlib.Path(gui).with_name("VERSION").read_text().strip()}).encode() + b"\n") == b"shown\n"
    assert settle() is second
    assert ask(b'{"version": "another"}\n') == b"yield\n"  # Makes way for another version
    assert second.wait(10) == 0
    third = start()
    time.sleep(1)
    assert settle() is third
    print("PASS single window")
finally:
    for p in alive():
        p.kill()
