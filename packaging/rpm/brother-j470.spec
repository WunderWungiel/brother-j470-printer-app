# SPDX-License-Identifier: GPL-3.0-or-later
# For Fedora and openSUSE. build-in-container.sh defines pkg_version,
# pkg_revision and, on openSUSE, dist.
%global debug_package %{nil}

Name:           brother-j470
Version:        %{pkg_version}
Release:        %{pkg_revision}%{?dist}
Summary:        Printer application for the Brother MFC-J470DW
License:        GPL-3.0-or-later
URL:            https://github.com/WunderWungiel/brother-j470-printer-app
Source0:        %{url}/releases/download/v%{version}/%{name}-%{version}.tar.gz
ExclusiveArch:  x86_64

BuildRequires:  gcc
BuildRequires:  meson >= 1.3
BuildRequires:  python3
BuildRequires:  systemd-rpm-macros
BuildRequires:  pkgconfig(avahi-client)
BuildRequires:  pkgconfig(cups)
BuildRequires:  pkgconfig(libjpeg)
BuildRequires:  pkgconfig(libpng)
BuildRequires:  pkgconfig(libxml-2.0)
BuildRequires:  pkgconfig(pam)
BuildRequires:  pkgconfig(pappl) >= 1.4
# For the test suite
BuildRequires:  avahi
BuildRequires:  curl
%if 0%{?suse_version}
# cups holds the ipptool test files.
BuildRequires:  cups
BuildRequires:  cups-client
BuildRequires:  dbus-1-daemon
BuildRequires:  dbus-1-tools
%else
BuildRequires:  /usr/bin/dbus-daemon
BuildRequires:  /usr/bin/dbus-uuidgen
BuildRequires:  /usr/bin/ippeveprinter
BuildRequires:  /usr/bin/ipptool
%endif

Recommends:     avahi
Recommends:     cups
Recommends:     nss-mdns
Recommends:     sane-airscan
Suggests:       simple-scan

%description
Prints to, scans from and reacts to the scan buttons of a Brother
MFC-J470DW over the network, without Brother's drivers. It runs as a
per-user service that CUPS sees as an IPP Everywhere printer and SANE
sees as an eSCL scanner.

%prep
%autosetup
# The setup steps are the ones the Arch package prints.
cp packaging/arch/brother-j470.install post.sh
cp packaging/arch/brother-j470.install postun.sh
echo 'if [ "$1" -eq 1 ]; then post_install; else post_upgrade; fi' >>post.sh
echo 'if [ "$1" -eq 0 ]; then post_remove; fi' >>postun.sh

%build
%meson -Dwerror=false -Dsystemd_user_unit_dir=/usr/lib/systemd/user
%meson_build

%check
%meson_test

%install
%meson_install

# No %%systemd_user_post: each user enables the service after setting the
# printer's address.
%post -f post.sh

%postun -f postun.sh

%files
%license LICENSE
%{_bindir}/brj
%{_bindir}/brother-j470
/usr/lib/systemd/user/brother-j470.service
# openSUSE's _docdir differs, but the unit file names this path.
/usr/share/doc/brother-j470
