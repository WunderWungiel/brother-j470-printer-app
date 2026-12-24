#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds the AUR package from the local source tarball. build.sh runs it as
# root in an Arch container.
# Usage: build-in-container.sh <target> <version>
set -euo pipefail

VERSION=${2:?usage: build-in-container.sh <target> <version>}

pacman -Syu --noconfirm >/dev/null
useradd --create-home builder
build=/home/builder/build
runuser -u builder -- mkdir "$build"
tarball=brother-j470-$VERSION.tar.gz
runuser -u builder -- bash /in/packaging/aur/render.sh "$VERSION" "/in/$tarball" "$build"
# makepkg uses a source file beside the PKGBUILD instead of downloading it.
runuser -u builder -- cp "/in/$tarball" "$build/"

mapfile -t packages < <(
  # shellcheck source=/dev/null
  . "$build/PKGBUILD"
  # shellcheck disable=SC2154
  printf '%s\n' "${depends[@]}" "${makedepends[@]}" "${checkdepends[@]}"
)
pacman -S --needed --noconfirm "${packages[@]}" >/dev/null
bash /in/packaging/start-avahi.sh

cd "$build"
cat .SRCINFO
runuser -u builder -- makepkg --noconfirm
# Leaves makepkg's brother-j470-debug package behind.
cp "brother-j470-$VERSION"-*.pkg.tar.zst /out/
