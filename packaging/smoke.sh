#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Installs a finished package, checks it, and removes it again.
# Usage: smoke.sh <package-file> <version>
# Changes the system: run it as root in a clean container (build.sh does).
set -euo pipefail

PACKAGE=$(realpath "${1:?usage: smoke.sh <package-file> <version>}")
VERSION=${2:?usage: smoke.sh <package-file> <version>}
NAME=brother-j470
UNIT=/usr/lib/systemd/user/$NAME.service

fail() {
  echo "FAIL: $*" >&2
  exit 1
}

# expect <what> <text> <output>: the output must contain the text.
expect() {
  [[ $3 == *"$2"* ]] || fail "$1 lacks '$2':"$'\n'"$3"
}

# In a subshell, because os-release also sets NAME and VERSION.
# shellcheck source=/dev/null
distribution=$(. /etc/os-release && echo "$ID-${VERSION_ID:-}")
bundles_pappl=
case "$distribution" in
  debian-13|ubuntu-24.04) bundles_pappl=yes ;;
esac

# Weak dependencies stay out, so that a missing hard one shows up.
case "$PACKAGE" in
  *.deb)
    export DEBIAN_FRONTEND=noninteractive
    apt-get -qq update
    if [[ $bundles_pappl ]]; then
      # Our static PAPPL must get along with the distribution's own.
      apt-get -qq install -y --no-install-recommends libpappl1t64
    fi
    install_package() { apt-get install -y --no-install-recommends "$PACKAGE"; }
    list_files() { dpkg -L "$NAME"; }
    remove_package() { apt-get remove -y "$NAME"; }
    ;;
  *.rpm)
    if command -v zypper >/dev/null; then
      zypper --non-interactive --quiet refresh
      install_package() {
        zypper --non-interactive install --no-recommends --allow-unsigned-rpm "$PACKAGE"
      }
      remove_package() { zypper --non-interactive remove "$NAME"; }
    else
      install_package() { dnf install -y --setopt=install_weak_deps=False "$PACKAGE"; }
      remove_package() { dnf remove -y "$NAME"; }
    fi
    list_files() { rpm -ql "$NAME"; }
    ;;
  *.pkg.tar.*)
    # Arch has no partial upgrades: bring the image up to date first.
    pacman -Syu --noconfirm >/dev/null
    install_package() { pacman -U --noconfirm "$PACKAGE"; }
    list_files() { pacman -Qlq "$NAME"; }
    remove_package() { pacman -R --noconfirm "$NAME"; }
    ;;
  *) fail "unknown package type: $PACKAGE" ;;
esac

output=$(install_package 2>&1) || fail "installing failed:"$'\n'"$output"
echo "$output"
expect 'the install output' "systemctl --user enable --now $NAME" "$output"

[[ $($NAME --version) == "$VERSION" ]] ||
  fail "$NAME --version printed '$($NAME --version)', not '$VERSION'"
expect 'brj' 'usage: brj' "$(brj 2>&1 || true)"

for program in "/usr/bin/$NAME" /usr/bin/brj; do
  libraries=$(ldd "$program")
  [[ $libraries != *'not found'* ]] || fail "$program misses libraries:"$'\n'"$libraries"
  if [[ $bundles_pappl && $libraries == *libpappl* ]]; then
    fail "$program uses the distribution's libpappl"
  fi
done

[[ -f $UNIT ]] || fail "$UNIT is missing"
grep -qx "ExecStart=/usr/bin/$NAME server" "$UNIT" || fail "$UNIT has the wrong ExecStart"
if [[ -d /etc/systemd/user ]]; then
  enabled=$(find /etc/systemd/user -name "$NAME.service")
  [[ -z $enabled ]] || fail "installing enabled the service: $enabled"
fi

# Container images may leave documentation out, so ask for the file list.
files=$(list_files)
grep -qx "/usr/share/doc/$NAME/usage.md" <<<"$files" ||
  fail "usage.md is not packaged uncompressed:"$'\n'"$files"

output=$(remove_package 2>&1) || fail "removing failed:"$'\n'"$output"
echo "$output"
expect 'the removal output' "systemctl --user disable --now $NAME" "$output"
[[ ! -e /usr/bin/$NAME ]] || fail "/usr/bin/$NAME is still there after removal"

echo "PASS: $(basename "$PACKAGE")"
