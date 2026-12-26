%global debug_package %{nil}
Name: cachy-pulse
Version: %{version_}
Release: 1
Summary: System monitor for temperatures, load, processes and history
License: MIT AND GPL-2.0-or-later
URL: https://github.com/coolio986/cachy-pulse
Recommends: openssh-clients
Recommends: python3
Recommends: polkit
Suggests: dkms

%description
Desktop window and terminal monitor with alerts, a crash-safe recorder and
other PCs over SSH. An optional plugin controls the CPU cooler's pump header.

%install
cp -a %{stage}/. %{buildroot}/

%files
/usr/bin/cachy-pulse
/usr/bin/cachy-pulse-gui
/usr/lib/cachy-pulse
/usr/share/cachy-pulse
/usr/share/cachy-pulse-agent
/usr/share/applications/cachy-pulse*.desktop
/usr/share/icons/hicolor/scalable/apps/cachy-pulse.svg
%license /usr/share/licenses/cachy-pulse
