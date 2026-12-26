#!/bin/sh
# Runs on the other PC, as the login user, in a temporary folder that agent-install.sh filled.
# Touches only ~/.local/bin/cachy-pulse-agent, ~/.local/share/cachy-pulse-agent and one line of ~/.ssh/authorized_keys.
set -eu
umask 077
agent=cachy-pulse-agent
share=$HOME/.local/share/cachy-pulse-agent
keys=$HOME/.ssh/authorized_keys

if [ "$1" = install ]; then
    # It sends its greeting at once and exits when its input is closed.
    works() { [ "$("./$1" 2>/dev/null < /dev/null | head -c 4)" = "CPA:" ]; }
    if command -v cc >/dev/null && cc -O2 -std=c11 -o built agent.c sampler.c pressure.c -lm -ldl && works built; then
        mv built $agent
    elif [ -f "prebuilt-$(uname -m)" ] && chmod 700 "prebuilt-$(uname -m)" && works "prebuilt-$(uname -m)"; then
        mv "prebuilt-$(uname -m)" $agent
    else
        echo "The ready-made agent does not run on this PC. Install a C compiler (gcc) there, then try again." >&2
        exit 3
    fi
    mkdir -p "$HOME/.local/bin"
    chmod 755 $agent
    mv -f $agent "$HOME/.local/bin/$agent.new"
    mv -f "$HOME/.local/bin/$agent.new" "$HOME/.local/bin/$agent"
    # The probes of the plugins on the PC that watches this one. They replace those of an earlier setup.
    mkdir -p "$share"
    rm -rf "$share/probes"
    if [ -d probes ]; then
        chmod -R u=rwX,go= probes
        for probe in probes/*; do case "$probe" in *.version | "probes/*") ;; *) chmod 700 "$probe" ;; esac; done
        cp -R probes "$share/probes"
    fi
fi

if [ -f key.pub ]; then
    read -r type blob rest < key.pub
    case "$type" in ssh-ed25519) ;; *) echo "Unexpected key type" >&2; exit 4 ;; esac
    case "$blob" in "" | *[!A-Za-z0-9+/=]*) echo "Malformed key" >&2; exit 4 ;; esac
    mkdir -p "$HOME/.ssh"
    [ -e "$keys" ] || : > "$keys"
    # Every other line stays. The new file replaces the old one in a single step.
    new=$(mktemp "$HOME/.ssh/.cachy-pulse.XXXXXX")
    grep -vF "$blob" "$keys" > "$new" || [ $? = 1 ]
    if [ "$1" = install ]; then
        option=; [ ! -f read-only ] || option=" --read-only"
        echo "restrict,command=\"~/.local/bin/$agent$option\" $type $blob cachy-pulse" >> "$new"
    fi
    if [ -L "$keys" ]; then cat "$new" > "$keys"; rm "$new"; else mv "$new" "$keys"; fi
fi

if [ "$1" = remove ]; then
    rm -rf "$HOME/.local/bin/$agent" "$share" "$HOME/.local/src/cachy-pulse-agent"
    rm -f "$HOME"/.local/state/cachy-pulse/btrfs-*.json # What the plugin Drive health remembers
    echo "Removed the agent and its key."
else
    echo "Installed."
fi
