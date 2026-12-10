#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# In-container: register the device, capture all traffic with it, run scanimage.
#   entry.sh [--interrupt-after SECONDS] <case> <scanimage args...>
# Writes /out/<case>.pcap, /out/<case>.pnm, /out/<case>.log
# --interrupt-after sends SIGINT to scanimage after SECONDS (cancel capture).
set -u
interrupt=
if [ "${1:-}" = --interrupt-after ]; then interrupt=$2; shift 2; fi
case=$1; shift
host=${BRJ_DEVICE_HOST:?BRJ_DEVICE_HOST not passed in}
brsaneconfig4 -a name=J470 model=MFC-J470DW nodename=$host >/dev/null
tcpdump -U -i any -s 0 -w "/out/$case.pcap" host "$host" 2>/out/"$case".tcpdump.log &
tpid=$!
sleep 1
if [ -n "$interrupt" ]; then
  scanimage -d 'brother4:net1;dev0' --format=pnm "$@" >"/out/$case.pnm" 2>"/out/$case.log" &
  spid=$!
  sleep "$interrupt"
  kill -INT $spid 2>/dev/null && echo "sent SIGINT after ${interrupt}s" >>"/out/$case.log"
  wait $spid
  rc=$?
  sleep 2   # let brscan4's cancel dialogue, if any, reach the wire
else
  scanimage -d 'brother4:net1;dev0' --format=pnm "$@" >"/out/$case.pnm" 2>"/out/$case.log"
  rc=$?
fi
sleep 1
kill -INT $tpid; wait $tpid 2>/dev/null
echo "scanimage rc=$rc" >>"/out/$case.log"
[ -n "${HOST_UID:-}" ] && chown "$HOST_UID" /out/"$case".* /out/"$case"-* 2>/dev/null
exit $rc
