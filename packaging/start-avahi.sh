#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Starts Avahi in a build container, as root. The test suite's fake printer,
# CUPS's ippeveprinter, does not start without it.
set -euo pipefail

mkdir -p /run/dbus
dbus-uuidgen --ensure
dbus-daemon --system --fork
options=(--daemonize --no-drop-root --no-rlimits)
# openSUSE builds Avahi without chroot support, and without the option.
if [[ $(avahi-daemon --help) == *--no-chroot* ]]; then
  options+=(--no-chroot)
fi
avahi-daemon "${options[@]}"
avahi-daemon --check
