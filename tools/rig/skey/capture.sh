#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Run Brother's brscan-skey in the brj-rig-skey container and capture its
# traffic with the device until Ctrl-C.
#   capture.sh <case> [brscan-skey-exe args...]
# Output: fixtures/private/skey/<case>.{pcap,log,events}  (gitignored)
# The container has no mDNS, so the host resolves the name and pins it.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../../.." && pwd)
out="$root/fixtures/private/skey"
mkdir -p "$out"
host=${BRJ_DEVICE_HOST:?set BRJ_DEVICE_HOST to the printer hostname, e.g. BRWxxxxxxxxxxxx.local}
ip=$(getent hosts "$host" | awk '{print $1; exit}')
[[ -n "$ip" ]] || { echo "cannot resolve $host (is nss-mdns set up?)" >&2; exit 2; }
exec docker run --rm --init --name brj-rig-skey --network host --cap-add NET_RAW --cap-add NET_ADMIN \
  --add-host "$host:$ip" -e BRJ_DEVICE_HOST="$host" -e HOST_UID="$(id -u):$(id -g)" -v "$out:/out" brj-rig-skey "$@"
