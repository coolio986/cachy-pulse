"""Reads a few frames from cachy-pulse-agent and checks them. Usage: agent-test.py [command to start the agent...]"""
import os
import struct
import subprocess
import sys
import tempfile
import time
from pathlib import Path

HELLO, USER, COMMAND, SAMPLE, SIGNALLED, PROBES, PROBE = range(1, 8)
SCRIPTS = {"good": "echo hello; exec sleep 0", "fails": "echo no; exit 3", "large": "head -c 3000000 /dev/zero", "leaves": "sleep 300 > /dev/null & echo $$ > $HOME/left; echo x; exec >&-", "args": "echo $#", "Bad_Name": "echo x"}


def probe_home():
    """A home folder with a few probes, for an agent on this PC."""
    home = Path(tempfile.mkdtemp())
    folder = home / ".local/share/cachy-pulse-agent/probes"
    folder.mkdir(parents=True)
    for name, script in SCRIPTS.items():
        (folder / name).write_text("#!/bin/sh\n" + script + "\n")
        (folder / name).chmod(0o755)
    (folder / "good.version").write_text("1.2.3\n")
    (home / "outside").write_text("#!/bin/sh\ntouch $HOME/escaped\n")
    (home / "outside").chmod(0o755)
    return home


def readable(path):
    try:
        return path.read_text(errors="replace")
    except OSError:
        return ""


def main():
    command = sys.argv[1:] or [str(Path(__file__).resolve().with_name("cachy-pulse-agent"))]
    target = subprocess.Popen(["sleep", "60"]) if not sys.argv[1:] else None
    home = probe_home() if target else None
    agent = subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE, env={**os.environ, "HOME": str(home)} if home else None)
    size = 0

    def frame():
        nonlocal size
        magic, kind, length = struct.unpack("<4sII", agent.stdout.read(12))
        assert magic == b"CPA:", magic
        size += 12 + length
        return kind, agent.stdout.read(length)

    try:
        kind, body = frame()
        assert kind == HELLO
        version, pulse, proc, group, uid, hz = struct.unpack("<4I2i", body)
        assert version == 1 and hz > 0
        start = time.monotonic()
        samples, commands, users, starts, sizes = 0, 0, 0, {}, []
        kind, body = frame()
        assert kind == PROBES
        if target:
            assert sorted(body.decode().splitlines()) == ["args ", "fails ", "good 1.2.3", "large ", "leaves "], body
        while samples < 5:
            kind, body = frame()
            commands += kind == COMMAND
            users += kind == USER
            if kind == COMMAND:
                pid, began = struct.unpack("<iQ", body[:12])
                starts[pid] = began
            if kind == SAMPLE:
                assert len(body) >= pulse and any((len(body) - pulse - n * group) % proc == 0 for n in range(513))
                samples += 1
                sizes.append(size)
        took = time.monotonic() - start
        assert commands and users
        if target:
            for line, want in ((f"signal {target.pid} 1 15", -1), (f"signal {target.pid} {starts[target.pid]} 10", 22), ("signal 1 5 15", 22),
                               (f"signal {target.pid} {starts[target.pid]} 15", 0)):
                agent.stdin.write((line + "\n").encode())
                agent.stdin.flush()
                while (reply := frame())[0] != SIGNALLED:
                    pass
                assert struct.unpack("<i", reply[1])[0] == want, (line, reply)
            assert target.wait(timeout=3) == -15
            lines = ["probe good", "probe fails", "probe large", "probe leaves", "probe args 1 2; x", "probe absent", "probe ../../../../outside", "probe Bad_Name", "probe /bin/sh"]
            agent.stdin.write(("\n".join(lines) + "\n").encode())
            agent.stdin.flush()
            answers, readings = {}, 0
            while len(answers) < 6 or readings < 2:
                kind, body = frame()
                readings += kind == SAMPLE
                if kind == PROBE:
                    answers[body[4:36].rstrip(b"\0").decode()] = struct.unpack("<i", body[:4])[0], body[36:]
            assert answers == {"good": (0, b"hello\n"), "fails": (3, b""), "large": (-3, b""), "leaves": (0, b"x\n"), "args": (0, b"0\n"), "absent": (-1, b"")}, answers
            assert not (home / "escaped").exists()
            left = int((home / "left").read_text())
            time.sleep(0.2)
            assert not [p for p in Path("/proc").glob("[0-9]*/stat") if readable(p).split(") ")[-1].split()[2:3] == [str(left)]], "a probe left something running"
        agent.stdin.close()
        agent.stdout.read()
        assert agent.wait(timeout=5) == 0
        print(f"PASS agent: 5 readings in {took:.1f} s, {(sizes[-1] - sizes[0]) / 4096:.0f} KiB each, {commands} command lines, {users} users, exits when its input closes")
    finally:
        for p in (agent, target):
            if p and p.poll() is None:
                p.kill()


if __name__ == "__main__":
    main()
