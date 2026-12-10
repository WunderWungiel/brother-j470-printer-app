#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Capture one scan case through Brother's brscan4 in the brj-rig-scan container.
#   capture.sh [--interrupt-after SECONDS] <case> <scanimage args...>
#   e.g. capture.sh fb-colour-300 --mode '24bit Color[Fast]' --resolution 300
# --interrupt-after sends SIGINT to scanimage after SECONDS (cancel capture).
# Output: fixtures/private/scan/<case>.{pcap,pnm,log}  (gitignored)
# The container has no mDNS, so the host resolves the name and pins it.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../../.." && pwd)
out="$root/fixtures/private/scan"
mkdir -p "$out"
host=${BRJ_DEVICE_HOST:?set BRJ_DEVICE_HOST to the printer hostname, e.g. BRWxxxxxxxxxxxx.local}
ip=$(getent hosts "$host" | awk '{print $1; exit}')
[[ -n "$ip" ]] || { echo "cannot resolve $host (is nss-mdns set up?)" >&2; exit 2; }
docker run --rm --network host --cap-add NET_RAW --cap-add NET_ADMIN \
  --add-host "$host:$ip" -e BRJ_DEVICE_HOST="$host" -e HOST_UID="$(id -u):$(id -g)" -v "$out:/out" brj-rig-scan "$@"
