#!/bin/sh
# Sets up a throwaway SSH server in Docker the way the window does, then checks what the new key can and cannot do.
# Usage: remote-test.sh IMAGE [with-compiler]   (Debian or Ubuntu image)
set -eu
cd "$(dirname "$0")"
work=$(mktemp -d) name=cachy-pulse-remote-$$
trap 'docker rm -f $name >/dev/null 2>&1; rm -rf "$work"' EXIT
docker run -d --name $name "$1" sleep 600 >/dev/null
docker exec -e DEBIAN_FRONTEND=noninteractive $name sh -c "apt-get update -qq && apt-get install -qqy --no-install-recommends openssh-server ${2:+gcc libc6-dev} >/dev/null 2>&1
    useradd -m -s /bin/bash tester && echo tester:correct-horse | chpasswd && mkdir -p /run/sshd /home/tester/.ssh
    printf 'ssh-ed25519 AAAAkeepme other' > /home/tester/.ssh/authorized_keys && chown -R tester /home/tester/.ssh && /usr/sbin/sshd"
host=$(docker inspect -f '{{range .NetworkSettings.Networks}}{{.IPAddress}}{{end}}' $name)
ssh-keygen -q -t ed25519 -N '' -C cachy-pulse -f "$work/key"
common="-F none -T -o UserKnownHostsFile=$work/known -o ConnectTimeout=8 -l tester"
# Stands in for the window's questions.
printf '#!/bin/sh\necho "$1" >> %s/asked\ncase "$1" in *yes/no*) echo "$TRUST" ;; *) echo "$SECRET" ;; esac\n' "$work" > "$work/ask"; chmod +x "$work/ask"
export SSH_ASKPASS="$work/ask" SSH_ASKPASS_REQUIRE=force TRUST=yes SECRET=correct-horse
unset SSH_AUTH_SOCK || true
mkdir -p "$work/plugins/one"
echo '{"version": "1.4.0"}' > "$work/plugins/one/plugin.json"
printf '#!/bin/sh\necho "probe as $(id -un)"\n' > "$work/plugins/one/probe"
export CACHY_PULSE_PROBES="$work/plugins"
setup() { sh ./agent-install.sh "$@" $common -o BatchMode=no -o StrictHostKeyChecking=ask -o NumberOfPasswordPrompts=1 -o IdentityFile=none -- "$host"; }
login="ssh $common -o BatchMode=yes -o StrictHostKeyChecking=yes -o IdentitiesOnly=yes -i $work/key"
keys() { docker exec $name cat /home/tester/.ssh/authorized_keys; }
no() { echo "FAIL: $1" >&2; exit 1; }

if TRUST=no setup --key "$work/key.pub" 2>/dev/null; then no "went on with an unconfirmed identity"; fi
if grep -q assword "$work/asked"; then no "asked for a password before the identity was confirmed"; fi
if SECRET=wrong setup --key "$work/key.pub" 2>/dev/null; then no "accepted a wrong password"; fi
if keys | grep -q cachy-pulse; then no "changed something without a login"; fi

setup --key "$work/key.pub" --read-only
setup --key "$work/key.pub" --read-only # Again, as for an update
[ "$(keys | grep -c cachy-pulse)" = 1 ] || no "the key is listed more than once"
keys | grep -q '^ssh-ed25519 AAAAkeepme other$' || no "another key was lost"
[ "$(docker exec $name stat -c '%a %U' /home/tester/.ssh/authorized_keys)" = "600 tester" ] || no "wrong permissions"
python3 agent-test.py $login -- "$host" "exec ~/.local/bin/cachy-pulse-agent"

# The key starts the agent whatever is asked for, and nothing else.
$login -- "$host" "touch ~/escaped" < /dev/null > "$work/out"
[ "$(head -c 4 "$work/out")" = CPA: ] || no "the key ran another command"
docker exec $name test ! -e /home/tester/escaped || no "the key ran another command"
if timeout 5 $login -N -o ExitOnForwardFailure=yes -R 47831:127.0.0.1:22 -- "$host" 2>/dev/null; then no "forwarding"; else [ $? != 124 ] || no "forwarding is allowed"; fi

# It runs the probes that were installed, and an update leaves the rights of the key alone.
probed() { { echo "probe one"; echo "probe ../../../../bin/cachy-pulse-agent"; sleep 2; } | $login -- "$host" x | tr -d '\0' | grep -a -o "$1" | head -n 1; }
[ "$(probed 'probe as tester')" = "probe as tester" ] || no "the probe did not run"
[ "$(probed 'one 1.4.0')" = "one 1.4.0" ] || no "the version of the probe is missing"
[ "$(docker exec $name stat -c '%a %U' /home/tester/.local/share/cachy-pulse-agent/probes/one)" = "700 tester" ] || no "wrong permissions of the probe"
before=$(keys); sed -i s/probe/check/ "$work/plugins/one/probe"
setup
[ "$(keys)" = "$before" ] || no "an update changed the keys"
[ "$(probed 'check as tester')" = "check as tester" ] || no "the probe was not updated"

# Read only: the agent refuses to signal, and does so once the option is gone from the key.
victim() { docker exec -u tester -d $name sleep 500; sleep 0.3; docker exec $name pgrep -n sleep; }
signalled() { python3 - "$1" $login -- "$host" x <<'PY'
import struct, subprocess, sys
pid = int(sys.argv[1])
p = subprocess.Popen(sys.argv[2:], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
def frame():
    magic, kind, size = struct.unpack("<4sII", p.stdout.read(12))
    assert magic == b"CPA:"
    return kind, p.stdout.read(size)
start = None
while start is None:
    kind, body = frame()
    if kind == 3 and struct.unpack("<i", body[:4])[0] == pid:
        start = struct.unpack("<Q", body[4:12])[0]
p.stdin.write(f"signal {pid} {start} 15\n".encode()); p.stdin.flush()
while True:
    kind, body = frame()
    if kind == 5:
        print(struct.unpack("<i", body)[0]); break
p.stdin.close()
PY
}
pid=$(victim)
[ "$(signalled "$pid")" = 1 ] || no "read only was not kept"
docker exec $name kill -0 "$pid" || no "read only ended a process"
setup --key "$work/key.pub"
[ "$(signalled "$pid")" = 0 ] || no "could not end a process although allowed"

setup --remove "$work/key.pub"
if keys | grep -q cachy-pulse; then no "the key is still there"; fi
keys | grep -q AAAAkeepme || no "another key was lost while removing"
docker exec $name test ! -e /home/tester/.local/bin/cachy-pulse-agent || no "the agent is still there"
docker exec $name test ! -e /home/tester/.local/share/cachy-pulse-agent || no "the probes are still there"
if $login -- "$host" true 2>/dev/null; then no "the removed key still works"; fi
echo "PASS remote setup on $1${2:+ $2}"
