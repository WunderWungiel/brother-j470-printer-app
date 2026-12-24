#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Starts Avahi in a build container, as root. The test suite's fake printer,
# CUPS's ippeveprinter, does not start without it.
set -euo pipefail

mkdir -p /run/dbus
dbus-uuidgen --ensure
dbus-daemon --system --fork
avahi-daemon --daemonize --no-drop-root --no-rlimits --no-chroot
avahi-daemon --check
