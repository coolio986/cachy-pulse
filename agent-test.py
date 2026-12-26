"""Reads a few frames from cachy-pulse-agent and checks them. Usage: agent-test.py [command to start the agent...]"""
import struct
import subprocess
import sys
import time
from pathlib import Path

HELLO, USER, COMMAND, SAMPLE, SIGNALLED = range(1, 6)


def main():
    command = sys.argv[1:] or [str(Path(__file__).resolve().with_name("cachy-pulse-agent"))]
    target = subprocess.Popen(["sleep", "60"]) if not sys.argv[1:] else None
    agent = subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE)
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
