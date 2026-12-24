#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Writes PKGBUILD, .SRCINFO and brother-j470.install for the AUR repository.
# Usage: render.sh <version> <source-tarball> <outdir>
# Needs makepkg, which refuses to run as root.
set -euo pipefail

USAGE='usage: render.sh <version> <source-tarball> <outdir>'
VERSION=${1:?$USAGE}
TARBALL=${2:?$USAGE}
OUTDIR=${3:?$USAGE}
HERE=$(cd "$(dirname "$0")" && pwd)

read -r sha256 _ < <(sha256sum "$TARBALL")
mkdir -p "$OUTDIR"
sed "s/@VERSION@/$VERSION/; s/@SHA256@/$sha256/" "$HERE/PKGBUILD.in" >"$OUTDIR/PKGBUILD"
cp "$HERE/../arch/brother-j470.install" "$OUTDIR/"
cd "$OUTDIR"
makepkg --printsrcinfo >.SRCINFO
