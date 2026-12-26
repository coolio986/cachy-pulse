#!/bin/sh
# Copies the agent's source to another PC over SSH and builds it there, so it matches that PC's libraries.
# Usage: agent-install.sh [ssh options] [--] HOST
# Leaves ~/.local/src/cachy-pulse-agent and ~/.local/bin/cachy-pulse-agent on the other PC. Nothing else.
set -e
cd "$(dirname "$0")"
tar -cf - agent.c sampler.c pressure.c sampler.h wire.h | ssh "$@" "sh -c '
set -e
command -v cc >/dev/null || { echo \"No C compiler (cc) on this PC. Install gcc first.\" >&2; exit 3; }
mkdir -p ~/.local/src/cachy-pulse-agent ~/.local/bin
cd ~/.local/src/cachy-pulse-agent
tar -xf -
cc -O2 -std=c11 -o cachy-pulse-agent agent.c sampler.c pressure.c -lm -ldl
mv -f cachy-pulse-agent ~/.local/bin/cachy-pulse-agent
echo installed'"
