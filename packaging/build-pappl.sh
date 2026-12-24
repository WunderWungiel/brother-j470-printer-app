#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds the pinned PAPPL as a static library, for distributions whose own
# PAPPL is older than 1.4.
# Usage: build-pappl.sh <prefix>
# Update the version and checksum here when PAPPL fixes a security problem.
set -euo pipefail

PREFIX=${1:?usage: build-pappl.sh <prefix>}
VERSION=1.4.13
SHA256=f8d955949dfe7f9377e65df7f280df6789d8a5c0ac3566ce346dfc2fd1cbc79e
URL=https://github.com/michaelrsweet/pappl/releases/download/v$VERSION/pappl-$VERSION.tar.gz

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"

curl -fsSL --retry 3 -o pappl.tar.gz "$URL"
if ! echo "$SHA256  pappl.tar.gz" | sha256sum --check --quiet; then
  echo "build-pappl.sh: $URL does not match its checksum" >&2
  exit 1
fi
tar -xzf pappl.tar.gz
cd "pappl-$VERSION"

./configure --prefix="$PREFIX" --libdir="$PREFIX/lib" \
  --disable-shared --disable-libusb --with-tls=gnutls --with-dnssd=avahi
make -j"$(nproc)" -C pappl
make -C pappl install

# Meson asks pkg-config for the shared-library flags. Make the private
# dependencies public, so that linking the static library finds them.
awk '
  /^Requires(\.private)?:/ { sub(/^[^:]*:/, ""); requires = requires " " $0; next }
  /^Libs(\.private)?:/     { sub(/^[^:]*:/, ""); libs = libs " " $0; next }
  { print }
  END { print "Requires:" requires; print "Libs:" libs }
' "$PREFIX/lib/pkgconfig/pappl.pc" >pappl.pc
install -m 644 pappl.pc "$PREFIX/lib/pkgconfig/pappl.pc"
