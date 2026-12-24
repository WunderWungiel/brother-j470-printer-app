#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds the .rpm. build.sh runs it as root in the distribution's container.
# Usage: build-in-container.sh <target> <version>
set -euo pipefail

TARGET=${1:?usage: build-in-container.sh <target> <version>}
VERSION=${2:?usage: build-in-container.sh <target> <version>}

defines=(--define "pkg_version $VERSION" --define "pkg_revision ${PACKAGE_REVISION:-1}")
case "$TARGET" in
  fedora*) ;;
  # openSUSE sets no dist, and the two file names would be the same.
  tumbleweed) defines+=(--define 'dist .tw') ;;
  leap16)     defines+=(--define 'dist .lp160') ;;
  *) echo "build-in-container.sh: unknown target $TARGET" >&2; exit 2 ;;
esac

if command -v zypper >/dev/null; then
  zypper --non-interactive --quiet refresh
  install_packages() {
    zypper --non-interactive --quiet install --no-recommends --capability "$@"
  }
  install_packages rpm-build shadow util-linux tar gzip
else
  install_packages() {
    dnf install -y --quiet --setopt=install_weak_deps=False "$@"
  }
  install_packages rpm-build shadow-utils util-linux tar gzip
fi

# Build as an ordinary user, like the test suite expects.
useradd --create-home builder
top=/home/builder/rpmbuild
mkdir -p "$top/SOURCES" "$top/SPECS"
cp "/in/brother-j470-$VERSION.tar.gz" "$top/SOURCES/"
cp /in/packaging/rpm/brother-j470.spec "$top/SPECS/"
chown -R builder: "$top"
spec=$top/SPECS/brother-j470.spec

mapfile -t requires < <(rpmspec "${defines[@]}" -q --buildrequires "$spec")
install_packages "${requires[@]}"
bash /in/packaging/start-avahi.sh

cd "$top"
runuser -u builder -- rpmbuild -bb --define "_topdir $top" "${defines[@]}" "$spec"
cp "$top"/RPMS/x86_64/*.rpm /out/
