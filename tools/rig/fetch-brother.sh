#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Download Brother's Linux packages for the dev-only capture rig.
# They land in fixtures/private/brother-pkgs/ (gitignored) and are never shipped.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
dest="$root/fixtures/private/brother-pkgs"
base=https://download.brother.com/pub/com/linux/linux/packages
pkgs=(
  mfcj470dwlpr-3.0.0-1.i386.deb
  mfcj470dwcupswrapper-3.0.0-1.i386.deb
  brscan4-0.4.11-1.amd64.deb
  brscan-skey-0.3.6-0.amd64.deb
)
mkdir -p "$dest"
for p in "${pkgs[@]}"; do
  if [[ ! -s "$dest/$p" ]]; then
    curl -fsSL --retry 3 -o "$dest/$p.part" "$base/$p"
    mv -f "$dest/$p.part" "$dest/$p"
  fi
done
sums="$here/SHA256SUMS"
if [[ ! -s "$sums" ]]; then
  (cd "$dest" && sha256sum "${pkgs[@]}") > "$sums"
  echo "wrote $sums (first run) — commit it"
fi
(cd "$dest" && sha256sum -c "$sums")
