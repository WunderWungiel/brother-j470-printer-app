#!/bin/sh
# In-container: register the device, capture all traffic with it, run scanimage.
#   entry.sh <case> <scanimage args...>
# Writes /out/<case>.pcap, /out/<case>.pnm, /out/<case>.log
set -u
case=$1; shift
host=${BRJ_DEVICE_HOST:?BRJ_DEVICE_HOST not passed in}
brsaneconfig4 -a name=J470 model=MFC-J470DW nodename=$host >/dev/null
tcpdump -U -i any -s 0 -w "/out/$case.pcap" host "$host" 2>/out/"$case".tcpdump.log &
tpid=$!
sleep 1
scanimage -d 'brother4:net1;dev0' --format=pnm "$@" >"/out/$case.pnm" 2>"/out/$case.log"
rc=$?
sleep 1
kill -INT $tpid; wait $tpid 2>/dev/null
echo "scanimage rc=$rc" >>"/out/$case.log"
[ -n "${HOST_UID:-}" ] && chown "$HOST_UID" /out/"$case".* /out/"$case"-* 2>/dev/null
exit $rc
