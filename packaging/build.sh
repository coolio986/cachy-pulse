#!/bin/sh
# Builds one package into dist/. Run in the matching container, as root, from the source folder:
#   deb       debian:12      (works on Debian 12+, Ubuntu 24.04+ and their relatives)
#   rpm       fedora:43      (works on Fedora 43+, openSUSE Tumbleweed)
#   arch      archlinux
#   appimage  debian:12      (needs glibc 2.36 or newer, brings its own Qt)
# "packaging/build.sh deps FORMAT" installs what the build needs first.
set -eu
version=$(cat VERSION)
root=$PWD/build/$1
export SOURCE_DATE_EPOCH="${SOURCE_DATE_EPOCH:-$(date +%s)}"

if [ "$1" = deps ]; then
    export DEBIAN_FRONTEND=noninteractive
    case $2 in
    deb) apt-get update -qq; apt-get install -qqy --no-install-recommends g++ make pkg-config qt6-base-dev dpkg-dev >/dev/null ;;
    appimage) apt-get update -qq; apt-get install -qqy --no-install-recommends g++ make pkg-config qt6-base-dev qt6-base-dev-tools qt6-wayland \
        libqt6svg6 qt6-qpa-plugins curl ca-certificates file patchelf >/dev/null ;;
    rpm) dnf install -qy gcc-c++ make rpm-build pkgconf-pkg-config qt6-qtbase-devel ;;
    arch) pacman -Syu --noconfirm --needed base-devel qt6-base >/dev/null ;;
    esac
    exit 0
fi

rm -rf "$root"; mkdir -p "$root" dist
stage() { make clean >/dev/null; make -j"$(nproc)"; make install PREFIX=/usr DESTDIR="$1"; }

case $1 in
deb)
    stage "$root/pkg"
    mkdir -p "$root/pkg/usr/share/doc/cachy-pulse" "$root/pkg/DEBIAN" "$root/debian"
    mv "$root/pkg/usr/share/licenses/cachy-pulse/LICENSE" "$root/pkg/usr/share/doc/cachy-pulse/copyright"
    rm -r "$root/pkg/usr/share/licenses"
    strip "$root/pkg/usr/bin/"* "$root/pkg/usr/lib/cachy-pulse/plugins/"*.so
    printf 'Source: cachy-pulse\n\nPackage: cachy-pulse\nArchitecture: any\n' > "$root/debian/control"
    needs=$(cd "$root" && dpkg-shlibdeps -O pkg/usr/bin/* pkg/usr/lib/cachy-pulse/plugins/*.so 2>/dev/null | sed -n 's/^shlibs:Depends=//p')
    [ -n "$needs" ]
    cat > "$root/pkg/DEBIAN/control" <<END
Package: cachy-pulse
Version: $version
Architecture: $(dpkg --print-architecture)
Maintainer: coolio986 <28740147+coolio986@users.noreply.github.com>
Section: utils
Priority: optional
Homepage: https://github.com/coolio986/cachy-pulse
Depends: $needs
Recommends: openssh-client, python3, pkexec | policykit-1, qt6-wayland, libqt6svg6
Suggests: dkms
Description: System monitor for temperatures, load, processes and history
 Desktop window and terminal monitor with alerts, a crash-safe recorder and
 other PCs over SSH. An optional plugin controls the CPU cooler's pump header.
END
    dpkg-deb --root-owner-group --build "$root/pkg" "dist/cachy-pulse_${version}_$(dpkg --print-architecture).deb"
    ;;
rpm)
    stage "$root/pkg"
    rpmbuild -bb --quiet --define "_topdir $root" --define "stage $root/pkg" --define "version_ $version" packaging/cachy-pulse.spec
    cp "$root"/RPMS/*/*.rpm dist/
    ;;
arch)
    # makepkg refuses to run as root.
    id builder >/dev/null 2>&1 || useradd -m builder
    sed "s/@VERSION@/$version/" packaging/PKGBUILD > "$root/PKGBUILD"
    mkdir "$root/source"
    tar -cf - --exclude=./build --exclude=./dist --exclude=./.git --exclude=./shots . | tar -xf - -C "$root/source"
    chown -R builder "$root"
    (cd "$root" && su builder -c "CACHY_PULSE_SOURCE='$root/source' PKGDEST='$root' makepkg -f")
    cp "$root"/*.pkg.tar.zst dist/
    ;;
appimage)
    stage "$root/AppDir"
    rm "$root/AppDir/usr/share/applications/cachy-pulse-terminal.desktop"
    sed -i 's/^Exec=.*/Exec=cachy-pulse-gui/' "$root/AppDir/usr/share/applications/cachy-pulse.desktop"
    cd "$root"
    fetch() { curl -fsSL --retry 3 -o "$1" "https://github.com/$2"; echo "$3  $1" | sha256sum -c --quiet; chmod +x "$1"; }
    fetch linuxdeploy linuxdeploy/linuxdeploy/releases/download/1-alpha-20251107-1/linuxdeploy-x86_64.AppImage c20cd71e3a4e3b80c3483cef793cda3f4e990aca14014d23c544ca3ce1270b4d
    fetch linuxdeploy-plugin-qt linuxdeploy/linuxdeploy-plugin-qt/releases/download/1-alpha-20250213-1/linuxdeploy-plugin-qt-x86_64.AppImage 15106be885c1c48a021198e7e1e9a48ce9d02a86dd0a1848f00bdbf3c1c92724
    fetch runtime AppImage/type2-runtime/releases/download/20251108/runtime-x86_64 2fca8b443c92510f1483a883f60061ad09b46b978b2631c807cd873a47ec260d
    export APPIMAGE_EXTRACT_AND_RUN=1 QMAKE=/usr/bin/qmake6 LDAI_RUNTIME_FILE="$root/runtime" LINUXDEPLOY_OUTPUT_VERSION="$version" ARCH=x86_64
    export EXTRA_PLATFORM_PLUGINS="libqoffscreen.so;libqwayland-generic.so;libqwayland-egl.so" EXTRA_QT_MODULES="svg;waylandcompositor"
    # Part of the graphics driver stack, which has to come from the PC, yet not every desktop installs this piece.
    install -Dm644 /usr/lib/x86_64-linux-gnu/libOpenGL.so.0 -t AppDir/usr/lib/fallback
    PATH="$root:$PATH" ./linuxdeploy --appdir AppDir --deploy-deps-only AppDir/usr/lib/cachy-pulse/plugins \
        --desktop-file AppDir/usr/share/applications/cachy-pulse.desktop --icon-file AppDir/usr/share/icons/hicolor/scalable/apps/cachy-pulse.svg \
        --custom-apprun ../../packaging/AppRun --plugin qt --output appimage
    cp Cachy_Pulse*.AppImage "../../dist/Cachy_Pulse-$version-x86_64.AppImage"
    ;;
*) echo "Usage: packaging/build.sh deb|rpm|arch|appimage" >&2; exit 1 ;;
esac
