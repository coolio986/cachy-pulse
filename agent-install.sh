#!/bin/sh
# Installs the agent on another PC over one SSH connection.
# Usage: agent-install.sh [--key PUBLIC_KEY_FILE [--read-only]] [ssh options] -- HOST
#        agent-install.sh --remove PUBLIC_KEY_FILE [ssh options] -- HOST
# CACHY_PULSE_PROBES names a folder of plugins. The probe of each one goes along, see wire.h.
# With --key, that key may from then on start the agent there and do nothing else.
set -eu
from=$(cd "$(dirname "$0")" && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mode=install
case "${1:-}" in
--remove) mode=remove; cat "$2" > "$work/key.pub"; shift 2 ;;
--key) cat "$2" > "$work/key.pub"; shift 2 ;;
esac
if [ "${1:-}" = --read-only ]; then : > "$work/read-only"; shift; fi
cp "$from/agent-setup.sh" "$work/"
if [ $mode = install ]; then
    cp "$from/agent.c" "$from/sampler.c" "$from/pressure.c" "$from/sampler.h" "$from/wire.h" "$work/"
    [ ! -f "$from/cachy-pulse-agent" ] || cp "$from/cachy-pulse-agent" "$work/prebuilt-$(uname -m)"
    mkdir "$work/probes"
    for probe in "${CACHY_PULSE_PROBES:-/nonexistent}"/*/probe; do
        [ -f "$probe" ] || continue
        id=$(basename "$(dirname "$probe")")
        cp "$probe" "$work/probes/$id"
        sed -n 's/.*"version": *"\([0-9.]*\)".*/\1/p' "$(dirname "$probe")/plugin.json" | head -n 1 > "$work/probes/$id.version"
    done
fi
tar -C "$work" -cf - . | ssh "$@" "sh -c 'umask 077; d=\$(mktemp -d) && cd \"\$d\" && tar -xf - && sh ./agent-setup.sh $mode; c=\$?; cd /; rm -rf \"\$d\"; exit \$c'"
