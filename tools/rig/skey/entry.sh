#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# In-container: register the device, capture all traffic with it, run
# brscan-skey in the foreground until stopped (Ctrl-C / docker stop).
#   entry.sh <case>
# Writes /out/<case>.pcap, /out/<case>.log (daemon), /out/<case>.events (script calls)
set -u
case=$1; shift
host=${BRJ_DEVICE_HOST:?BRJ_DEVICE_HOST not passed in}
brsaneconfig4 -a name=J470 model=MFC-J470DW nodename=$host >/dev/null
# Log every button-script invocation (args = device name etc.), then run Brother's script
# so the device sees the normal follow-up scan session.
for s in /opt/brother/scanner/brscan-skey/script/*.sh; do
  mv "$s" "$s.orig"
  printf '#!/bin/bash\necho "$(date +%%T) %s $*" >>/out/%s.events\nexec bash %s.orig "$@"\n' \
    "$(basename "$s")" "$case" "$s" >"$s"
done
tcpdump -U -i any -s 0 -w "/out/$case.pcap" host "$host" 2>/out/"$case".tcpdump.log &
tpid=$!
sleep 1
stop() { kill $spid 2>/dev/null; sleep 1; kill -INT $tpid; wait $tpid 2>/dev/null
  [ -n "${HOST_UID:-}" ] && chown "$HOST_UID" /out/"$case".* 2>/dev/null; exit 0; }
trap stop INT TERM
/opt/brother/scanner/brscan-skey/brscan-skey-exe -f "$@" >/out/"$case".log 2>&1 &
spid=$!
wait $spid
stop
