#!/bin/sh
# Clicks through the Add PC wizard against an SSH server on the same system.
# Changes users and SSH, so run it only in a throwaway container, as root:
#   docker run --rm -v "$PWD:/src:ro" ubuntu:24.04 /src/wizard-test.sh
set -eu
[ -e /.dockerenv ] || { echo "Run this in a throwaway container." >&2; exit 1; }
export DEBIAN_FRONTEND=noninteractive
apt-get update -qq
apt-get install -qqy --no-install-recommends g++ make pkg-config qt6-base-dev openssh-server openssh-client >/dev/null 2>&1
mkdir -p /run/sshd /work
(cd /src && tar -cf - --exclude=./.git --exclude=./dist --exclude=./build --exclude=./shots --exclude='*.o' --exclude='*.so' \
    --exclude=./gui-test --exclude=./cachy-pulse-agent .) | tar -xf - -C /work
cd /work
make -j"$(nproc)" gui-test cachy-pulse-agent >/dev/null
mkdir -p /work/bin /work/share/cachy-pulse-agent
mv gui-test bin/
cp agent.c sampler.c pressure.c sampler.h wire.h agent-install.sh agent-setup.sh cachy-pulse-agent share/cachy-pulse-agent/
useradd -m -s /bin/bash watched; echo watched:correct-horse | chpasswd
useradd -m -s /bin/bash viewer; chown -R viewer /work
cat > /tmp/click <<'END'
#!/bin/sh
cd /work && QT_QPA_PLATFORM=offscreen PULSE_TEST_SECRET=$1 PULSE_TEST_WIZARD=$2 timeout 60 ./bin/gui-test 2>/dev/null
END
chmod 755 /tmp/click
click() { su - viewer -c "/tmp/click '$1' '$2'"; }
expect() { # WORDS SECRET HOST,USER
    out=$(click "$2" "$3" || true)
    case "$out" in *"$1"*) echo "ok: $1" ;; *) echo "FAIL: expected '$1', got: $out" >&2; exit 1 ;; esac
}
expect "SSH server is not running" x 127.0.0.1,watched
expect "No PC with this name" x no-such-pc.invalid,watched
/usr/sbin/sshd
expect "login was refused" wrong 127.0.0.1,watched
[ ! -e /home/watched/.local/bin/cachy-pulse-agent ] || { echo "FAIL: installed without a login" >&2; exit 1; }
expect "● Ready" correct-horse 127.0.0.1,watched
grep -q '^restrict,command="~/.local/bin/cachy-pulse-agent --read-only" ssh-ed25519 ' /home/watched/.ssh/authorized_keys
if grep -rq correct-horse /home/viewer /work/shots 2>/dev/null; then echo "FAIL: the password was stored" >&2; exit 1; fi
# An update reaches the PC, is checked there, and a PC that is off does not keep the others from theirs.
plugin=/home/viewer/.local/share/cachy-pulse/plugins/one
su - viewer -c "mkdir -p $plugin"
printf '#!/bin/sh\necho "{}"\n' > $plugin/probe; chmod 755 $plugin/probe
for v in 1.0.0 1.1.0; do
    echo '{"id": "one", "title": "One", "version": "'$v'", "api": 4}' > $plugin/plugin.json; chown -R viewer /home/viewer/.local
    out=$(su - viewer -c "cd /work && QT_QPA_PLATFORM=offscreen PULSE_TEST_SECRET=correct-horse PULSE_TEST_UPDATE=127.0.0.1,watched,no-such-pc.invalid timeout 60 ./bin/gui-test 2>/dev/null" || true)
    case "$out" in *"▲ Gone: not updated"*"● There: updated, and the new version answers"*) echo "ok: update to $v" ;; *) echo "FAIL: update said: $out" >&2; exit 1 ;; esac
    [ "$(cat /home/watched/.local/share/cachy-pulse-agent/probes/one.version)" = $v ] || { echo "FAIL: $v did not arrive" >&2; exit 1; }
done
rm /etc/ssh/ssh_host_*; ssh-keygen -A >/dev/null; kill "$(cat /run/sshd.pid)"; sleep 1; /usr/sbin/sshd
expect "not the PC seen before" correct-horse 127.0.0.1,watched
printf 'PasswordAuthentication no\nKbdInteractiveAuthentication no\n' > /etc/ssh/sshd_config.d/00-test.conf
kill "$(cat /run/sshd.pid)"; sleep 1; /usr/sbin/sshd
su - viewer -c 'rm ~/.ssh/known_hosts; ssh-keyscan 127.0.0.1 2>/dev/null > ~/.ssh/known_hosts'
expect "does not accept passwords" x 127.0.0.1,watched
echo "PASS wizard"
