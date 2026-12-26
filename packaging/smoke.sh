#!/bin/sh
# Installs a package from dist/ on a clean system and starts it. Usage, as root in a container: packaging/smoke.sh FORMAT
set -eu
export DEBIAN_FRONTEND=noninteractive QT_QPA_PLATFORM=offscreen QT_FORCE_STDERR_LOGGING=1 HOME=/tmp/smoke
mkdir -p "$HOME"
gui=cachy-pulse-gui tui=cachy-pulse
case $1 in
deb) apt-get update -qq; apt-get install -qqy --no-install-recommends ./dist/*.deb >/dev/null ;;
rpm) if command -v dnf >/dev/null; then dnf install -qy --setopt=install_weak_deps=False ./dist/*.rpm
     else for try in 1 2 3 4; do zypper -nq refresh && break; sleep 20; done # Its mirrors are often mid-update
       zypper -nq --no-gpg-checks install --no-recommends --allow-unsigned-rpm ./dist/*.rpm; fi ;;
arch) pacman -Syu --noconfirm >/dev/null; pacman -U --noconfirm ./dist/*.pkg.tar.zst >/dev/null ;;
appimage) # Only what every desktop has: the AppImage must bring the rest.
    if command -v apt-get >/dev/null; then apt-get update -qq; apt-get install -qqy --no-install-recommends libgl1 libegl1 libfontconfig1 libx11-6 libxcb1 libharfbuzz0b >/dev/null
    else dnf install -qy --setopt=install_weak_deps=False libglvnd-glx libglvnd-egl fontconfig libX11 libxcb; fi
    export APPIMAGE_EXTRACT_AND_RUN=1
    gui=$(echo "$PWD"/dist/*.AppImage) tui=$gui; chmod +x "$gui" ;;
esac
"$tui" --once | grep -q 'CPU' || { echo "terminal monitor printed no readings" >&2; exit 1; }
code=0
timeout 6 "$gui" > /tmp/gui.log 2>&1 || code=$?
cat /tmp/gui.log
[ "$code" = 124 ] || { echo "the window ended by itself with code $code" >&2; exit 1; }
if grep -q 'Skipped plugin' /tmp/gui.log; then exit 1; fi
echo "PASS $1"
