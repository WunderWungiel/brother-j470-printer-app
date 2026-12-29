#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds, tests and smoke-tests the package for one distribution, in Docker.
# Usage: build.sh <target> [outdir]
#   target: debian13, ubuntu24.04, ubuntu26.04, fedora43, fedora44, fedora45,
#           tumbleweed, leap16 or arch; "source" makes only the source tarball
#   outdir: where the results go (default: dist/ in this checkout)
# It packages the last commit, not uncommitted changes.
# PACKAGE_REVISION sets the package revision (default 1).
set -euo pipefail

usage() {
  sed -n '4,10s/^# //p' "$0" >&2
  exit 2
}

[[ $# -ge 1 && $# -le 2 ]] || usage
TARGET=$1
ROOT=$(cd "$(dirname "$0")/.." && pwd)
OUTDIR=${2:-$ROOT/dist}

case "$TARGET" in
  source)      image='' family='' ;;
  debian13)    image=debian:trixie family=debian ;;
  ubuntu24.04) image=ubuntu:24.04 family=debian ;;
  ubuntu26.04) image=ubuntu:26.04 family=debian ;;
  fedora43)    image=fedora:43 family=rpm ;;
  fedora44)    image=fedora:44 family=rpm ;;
  fedora45)    image=fedora:45 family=rpm ;;
  tumbleweed)  image=opensuse/tumbleweed family=rpm ;;
  leap16)      image=opensuse/leap:16.0 family=rpm ;;
  arch)        image=archlinux:base-devel family=aur ;;
  *) usage ;;
esac

VERSION=$(git -C "$ROOT" show HEAD:meson.build | sed -n "s/^  version: '\([^']*\)',\$/\1/p")
[[ -n $VERSION ]] || { echo "build.sh: no version in meson.build" >&2; exit 1; }

mkdir -p "$OUTDIR"
OUTDIR=$(cd "$OUTDIR" && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir "$work/in" "$work/out"

tarball=brother-j470-$VERSION.tar.gz
git -C "$ROOT" archive --format=tar.gz --prefix="brother-j470-$VERSION/" \
  -o "$work/in/$tarball" HEAD
if [[ $TARGET == source ]]; then
  cp "$work/in/$tarball" "$OUTDIR/"
  echo "$OUTDIR/$tarball"
  exit 0
fi
tar -xzf "$work/in/$tarball" -C "$work/in" --strip-components=1 "brother-j470-$VERSION/packaging"

script=packaging/$family/build-in-container.sh
[[ -f $work/in/$script ]] || { echo "build.sh: HEAD has no $script" >&2; exit 1; }

# The container script finds the source tarball and packaging/ in /in, and
# leaves the finished packages in /out.
docker run --rm --init -e PACKAGE_REVISION="${PACKAGE_REVISION:-1}" \
  -v "$work/in:/in:ro" -v "$work/out:/out" \
  "$image" bash "/in/$script" "$TARGET" "$VERSION"

packages=("$work/out"/*)
if [[ ${#packages[@]} -ne 1 || ! -f ${packages[0]} ]]; then
  echo "build.sh: expected one package, got: ${packages[*]##*/}" >&2
  exit 1
fi
name=${packages[0]##*/}

docker run --rm --init -v "$work/in:/in:ro" -v "$work/out:/out:ro" \
  "$image" bash /in/packaging/smoke.sh "/out/$name" "$VERSION"

cp "$work/out/$name" "$OUTDIR/"
echo "$OUTDIR/$name"
