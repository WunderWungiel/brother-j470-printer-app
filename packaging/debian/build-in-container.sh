#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds the .deb. build.sh runs it as root in the distribution's container.
# Usage: build-in-container.sh <target> <version>
set -euo pipefail

TARGET=${1:?usage: build-in-container.sh <target> <version>}
VERSION=${2:?usage: build-in-container.sh <target> <version>}
MAINTAINER='Wunder Wungiel <WunderWungiel@users.noreply.github.com>'

bundles_pappl=
case "$TARGET" in
  debian13)    suffix=~deb13 bundles_pappl=yes ;;
  ubuntu24.04) suffix=~ubuntu24.04 bundles_pappl=yes ;;
  ubuntu26.04) suffix=~ubuntu26.04 ;;
  *) echo "build-in-container.sh: unknown target $TARGET" >&2; exit 2 ;;
esac

export DEBIAN_FRONTEND=noninteractive
apt-get -qq update
apt-get -qq install -y --no-install-recommends build-essential >/dev/null

# Build as an ordinary user, like the test suite expects.
useradd --create-home builder
build=/home/builder/build
mkdir "$build"
tar -xzf "/in/brother-j470-$VERSION.tar.gz" -C "$build"
src=$build/brother-j470-$VERSION
cp -R "$src/packaging/debian" "$src/debian"
rm "$src/debian/build-in-container.sh"

if [[ $bundles_pappl ]]; then
  pappl_deps='libgnutls28-dev, zlib1g-dev, ca-certificates'
  cat "$src/debian/copyright.pappl" >>"$src/debian/copyright"
else
  pappl_deps='libpappl-dev (>= 1.4)'
fi
rm "$src/debian/copyright.pappl"
sed -i "s/@PAPPL_BUILD_DEPENDS@/$pappl_deps/; s/@MAINTAINER@/$MAINTAINER/" "$src/debian/control"

# The setup steps are the ones the Arch package prints.
for script in postinst postrm; do
  sed -i -e "/^#MESSAGES#\$/{r $src/packaging/arch/brother-j470.install" -e 'd}' \
    "$src/debian/$script"
done

cat >"$src/debian/changelog" <<CHANGELOG
brother-j470 ($VERSION-${PACKAGE_REVISION:-1}$suffix) unstable; urgency=medium

  * Release $VERSION. See
    https://github.com/WunderWungiel/brother-j470-printer-app/releases

 -- $MAINTAINER  $(date -R)
CHANGELOG
chown -R builder: "$build"

apt-get -qq build-dep -y --no-install-recommends "$src" >/dev/null

bash "$src/packaging/start-avahi.sh"

cd "$src"
if [[ $bundles_pappl ]]; then
  # Same hardening flags as the package itself.
  runuser -u builder -- env \
    CFLAGS="$(dpkg-buildflags --get CFLAGS) -fPIC" \
    CPPFLAGS="$(dpkg-buildflags --get CPPFLAGS)" \
    bash packaging/build-pappl.sh "$build/pappl"
  export PKG_CONFIG_PATH=$build/pappl/lib/pkgconfig
fi
runuser -u builder -- dpkg-buildpackage -b -uc -us
cp "$build"/*.deb /out/
