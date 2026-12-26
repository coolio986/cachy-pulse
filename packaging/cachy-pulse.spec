%global debug_package %{nil}
Name: cachy-pulse
Version: %{version_}
Release: 1
Summary: System monitor for temperatures, load, processes and history
License: MIT
URL: https://github.com/coolio986/cachy-pulse
Recommends: openssh-clients
Recommends: polkit
Suggests: python3
Suggests: dkms

%description
Desktop window and terminal monitor with alerts, a crash-safe recorder and
other PCs over SSH. Plugins for particular hardware are available separately.

%install
cp -a %{stage}/. %{buildroot}/

%files
/usr/bin/cachy-pulse
/usr/bin/cachy-pulse-gui
/usr/share/cachy-pulse-agent
/usr/share/applications/cachy-pulse*.desktop
/usr/share/icons/hicolor/scalable/apps/cachy-pulse.svg
%license /usr/share/licenses/cachy-pulse
