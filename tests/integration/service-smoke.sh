#!/usr/bin/env bash
# Service smoke test: brother-j470 in front of an ippeveprinter fake.
# Usage: service-smoke.sh <brother-j470 binary> <mkpwg binary>
set -euo pipefail

SERVICE=${1:?usage: service-smoke.sh brother-j470 mkpwg}
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
MKPWG=${2:?usage: service-smoke.sh brother-j470 mkpwg}

for tool in ippeveprinter ipptool; do
  if ! command -v "$tool" >/dev/null; then
    echo "SKIP: $tool not in PATH"
    exit 77
  fi
done

free_port() {
  python3 -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1",0)); print(s.getsockname()[1]); s.close()'
}

TMP=$(mktemp -d)
FAKE_PID=
RAW_PID=
SVC_PID=
cleanup() {
  local rc=$?
  # A killed fake's wait returns 143; under set -e that would end cleanup.
  [[ -n $SVC_PID ]] && kill "$SVC_PID" 2>/dev/null && wait "$SVC_PID" 2>/dev/null || true
  [[ -n $RAW_PID ]] && kill "$RAW_PID" 2>/dev/null && wait "$RAW_PID" 2>/dev/null || true
  [[ -n $FAKE_PID ]] && kill "$FAKE_PID" 2>/dev/null && wait "$FAKE_PID" 2>/dev/null || true
  rm -rf "$TMP"
  exit "$rc"
}
trap cleanup EXIT

fail() {
  echo "FAIL: $*"
  echo "--- service log"; cat "$TMP/service.log" 2>/dev/null || true
  echo "--- fake log"; tail -n 40 "$TMP/fake.log" 2>/dev/null || true
  echo "--- fake 9100 log"; cat "$TMP/raw.log" 2>/dev/null || true
  exit 1
}

# wait_for <seconds> <command...>: retry the command every 0.25 s.
wait_for() {
  local secs=$1; shift
  local end=$((SECONDS + secs))
  until "$@" >/dev/null 2>&1; do
    ((SECONDS < end)) || return 1
    sleep 0.25
  done
}

# 1. Fake device.
FAKE_PORT=$(free_port)
mkdir -p "$TMP/fake-out"
# Like the J470DW: PWG raster, duplex, copies 1-99. (-a excludes -f/-2 and
# adds to the defaults, so only attributes the defaults lack go here.)
cat >"$TMP/fake.conf" <<'CONF'
ATTR keyword sides-supported one-sided,two-sided-long-edge,two-sided-short-edge
ATTR keyword pwg-raster-document-type-supported srgb_8,sgray_8
ATTR keyword pwg-raster-document-sheet-back rotated
ATTR resolution pwg-raster-document-resolution-supported 300dpi
ATTR rangeOfInteger copies-supported 1-99
CONF
# -vv logs each request's attributes, which step 5 checks.
ippeveprinter -p "$FAKE_PORT" -n localhost -r off -k -vv -a "$TMP/fake.conf" \
  -d "$TMP/fake-out" "Fake J470" >"$TMP/fake.log" 2>&1 &
FAKE_PID=$!
# The stock get-printer-attributes.test EXPECTs more than this fake has.
cat >"$TMP/ping.test" <<'TEST'
{
  OPERATION Get-Printer-Attributes
  GROUP operation-attributes-tag
  ATTR charset attributes-charset utf-8
  ATTR language attributes-natural-language en
  ATTR uri printer-uri $uri
  STATUS successful-ok
}
TEST
wait_for 15 ipptool -q "ipp://localhost:$FAKE_PORT/ipp/print" "$TMP/ping.test" ||
  fail "fake printer did not come up"

# Raw 9100 fake: each connection becomes $TMP/raw-out/job-N.hbp.
RAW_PORT=$(free_port)
python3 -I "$HERE/fake9100.py" "$RAW_PORT" "$TMP/raw-out" >"$TMP/raw.log" 2>&1 &
RAW_PID=$!
wait_for 10 python3 -c "import socket; socket.create_connection(('127.0.0.1', $RAW_PORT)).close()" ||
  fail "fake 9100 did not come up"
# The probe above was connection 1.
wait_for 5 test -e "$TMP/raw-out/job-1.hbp" || fail "fake 9100 did not record the probe"
rm -f "$TMP/raw-out/job-1.hbp"

# start_service <state dir> <spool dir>: runs the service, sets SVC_PID/URI.
start_service() {
  PORT=$(free_port)
  BRJ_DEVICE_HOST=127.0.0.1 BRJ_DEVICE_IPP_PORT=$FAKE_PORT BRJ_DEVICE_RAW_PORT=$RAW_PORT \
    BRJ_LISTEN_PORT=$PORT BRJ_STATE_DIR="$1" BRJ_SPOOL_DIR="$2" \
    "$SERVICE" server -o log-level=debug -o log-file="$TMP/service.log" &
  SVC_PID=$!
  URI="ipp://localhost:$PORT/ipp/print"
  wait_for 15 ipptool -q "$URI" get-printer-attributes.test ||
    fail "service did not answer Get-Printer-Attributes within 15 s"
}

stop_service() {
  kill "$SVC_PID" && wait "$SVC_PID" 2>/dev/null || true
  SVC_PID=
}

# 2. Service.
mkdir -p "$TMP/state" "$TMP/spool/passthru" "$TMP/spool/hbp"
# Left behind by a killed service; startup must remove them.
touch "$TMP/spool/passthru/brj-job-stale" "$TMP/spool/hbp/brj-job-stale"
start_service "$TMP/state" "$TMP/spool"

# 3. Attributes.
ATTRS=$(ipptool -tv "$URI" get-printer-attributes.test)
grep -q 'printer-make-and-model (textWithoutLanguage) = Brother MFC-J470DW$' <<<"$ATTRS" ||
  fail "printer-make-and-model is not 'Brother MFC-J470DW'"
grep 'document-format-supported' <<<"$ATTRS" | grep -q 'image/pwg-raster' ||
  fail "document-format-supported lacks image/pwg-raster"
# CUPS's "everywhere" PPD turns print-color-mode-default=auto into *Gray, so
# every CUPS job would print grey. The device itself defaults to color.
grep -q 'print-color-mode-default (keyword) = color$' <<<"$ATTRS" ||
  fail "print-color-mode-default is not 'color' (CUPS would default to Gray)"

# Borderless is offered (libbrj downgrades sizes that can't do it).
grep 'media-col-database' <<<"$ATTRS" |
  grep -q 'media-bottom-margin=0 media-left-margin=0 media-right-margin=0 media-size={x-dimension=21000 y-dimension=29700}' ||
  fail "media-col-database lacks A4 with 0 margins"
# "all" covers only registered IPP names; vendor attributes must be asked for.
cat >"$TMP/vendor.test" <<'TEST'
{
  OPERATION Get-Printer-Attributes
  GROUP operation-attributes-tag
  ATTR charset attributes-charset utf-8
  ATTR language attributes-natural-language en
  ATTR uri printer-uri $uri
  ATTR keyword requested-attributes brother-quality-supported,brother-quality-default,brother-ink-save-supported,brother-ink-save-default,brother-rendering-supported,brother-rendering-default
  STATUS successful-ok
}
TEST
VATTRS=$(ipptool -tv "$URI" "$TMP/vendor.test")
grep -q 'brother-quality-supported (1setOf keyword) = standard,photographic$' <<<"$VATTRS" &&
  grep -q 'brother-quality-default (keyword) = standard$' <<<"$VATTRS" &&
  grep -q 'brother-ink-save-supported (1setOf keyword) = off,on$' <<<"$VATTRS" &&
  grep -q 'brother-ink-save-default (keyword) = off$' <<<"$VATTRS" &&
  grep -q 'brother-rendering-supported (1setOf keyword) = native,printer$' <<<"$VATTRS" &&
  grep -q 'brother-rendering-default (keyword) = printer$' <<<"$VATTRS" ||
  fail "vendor attributes wrong: $VATTRS"
[[ -s $TMP/state/state.conf ]] || fail "state.conf was not written on first start"
[[ ! -e $TMP/spool/passthru/brj-job-stale ]] || fail "stale pass-through spool file was not removed"
[[ ! -e $TMP/spool/hbp/brj-job-stale ]] || fail "stale HBP spool file was not removed"

num_files() { local f=("$1"/$2); [[ -e ${f[0]} ]] && echo ${#f[@]} || echo 0; }
num_output() { num_files "$TMP/fake-out" '*'; }
num_raw() { num_files "$TMP/raw-out" 'job-*.hbp'; }
has_outputs() { (($(num_output) >= $1)); }
has_raw() { (($(num_raw) >= $1)); }
spool_empty() {
  [[ -z $(ls -A "$1/passthru" 2>/dev/null) && -z $(ls -A "$1/hbp" 2>/dev/null) ]]
}
# check_hbp <file> <pages>: a well-formed HBP stream with that many pages.
check_hbp() {
  python3 -I "$ROOT/tools/hbpdump.py" "$1" --strict >/dev/null 2>"$TMP/hbpdump.err" ||
    fail "$1 is not a valid HBP stream: $(cat "$TMP/hbpdump.err")"
  local n
  n=$(python3 -I "$ROOT/tools/hbpdump.py" "$1" --summary | wc -l)
  ((n == $2)) || fail "$1 has $n pages, expected $2"
}

# set_rendering native|printer: Set-Printer-Attributes brother-rendering-default.
set_rendering() {
  cat >"$TMP/set-printer.test" <<TEST
{
  OPERATION Set-Printer-Attributes
  GROUP operation-attributes-tag
  ATTR charset attributes-charset utf-8
  ATTR language attributes-natural-language en
  ATTR uri printer-uri \$uri
  GROUP printer-attributes-tag
  ATTR keyword brother-rendering-default $1
  STATUS successful-ok
}
TEST
  ipptool -q "$URI" "$TMP/set-printer.test" ||
    fail "Set-Printer-Attributes brother-rendering-default=$1 failed"
}

# 4. With brother-rendering=native (the default is printer, Phase 2 Task 9
# exit criterion), a job goes to the raw port as HBP, not to the device's IPP.
set_rendering native
"$MKPWG" "$TMP/page.pwg"
ipptool -q -f "$TMP/page.pwg" -d filetype=image/pwg-raster "$URI" print-job.test ||
  fail "Print-Job to the service failed"
wait_for 20 has_raw 1 || fail "no HBP job reached the fake 9100 within 20 s"
check_hbp "$TMP/raw-out/job-2.hbp" 1
(($(num_output) == 0)) || fail "the native job also reached the IPP fake"
wait_for 5 spool_empty "$TMP/spool" || fail "spool not empty after the native job"

# 5. PAPPL does not repeat PWG raster pages per copy; the HBP job must.
"$MKPWG" "$TMP/two.pwg" 2
sed 's/ATTR integer copies 1/ATTR integer copies 2/' \
  "$(dirname "$(command -v ipptool)")/../share/cups/ipptool/print-job.test" >"$TMP/copies2.test"
ipptool -q -f "$TMP/two.pwg" -d filetype=image/pwg-raster "$URI" "$TMP/copies2.test" ||
  fail "Print-Job copies=2 to the service failed"
wait_for 20 has_raw 2 || fail "copies=2 job did not reach the fake 9100 within 20 s"
check_hbp "$TMP/raw-out/job-3.hbp" 4
wait_for 5 spool_empty "$TMP/spool" || fail "spool not empty after the copies job"

# 6. brother-rendering=printer switches to pass-through; copies reach the
# device's IPP.
set_rendering printer
ipptool -q -f "$TMP/two.pwg" -d filetype=image/pwg-raster "$URI" "$TMP/copies2.test" ||
  fail "pass-through Print-Job to the service failed"
wait_for 20 has_outputs 1 || fail "pass-through job did not reach the IPP fake within 20 s"
grep -q '^ *copies (integer) 2$' "$TMP/fake.log" ||
  fail "copies=2 was not passed to the device"
(($(num_raw) == 2)) || fail "the pass-through job also reached the fake 9100"
wait_for 5 spool_empty "$TMP/spool" || fail "spool not empty after the pass-through job"
# The device takes 300 dpi PWG only; a 600 dpi job is passed on halved.
"$MKPWG" "$TMP/page600.pwg" 1 600
ipptool -q -f "$TMP/page600.pwg" -d filetype=image/pwg-raster "$URI" print-job.test ||
  fail "600 dpi pass-through Print-Job to the service failed"
wait_for 20 has_outputs 2 || fail "600 dpi pass-through job did not reach the IPP fake within 20 s"
newest=$(ls -t "$TMP"/fake-out/* | head -n 1)
# PWG header: HWResolution at byte 276 after the 4-byte sync word; width at 372.
read -r xres yres width height < <(python3 -I -c '
import struct, sys
d = open(sys.argv[1], "rb").read(4 + 1796)
x, y = struct.unpack(">II", d[280:288]); w, h = struct.unpack(">II", d[376:384])
print(x, y, w, h)' "$newest")
[[ "$xres $yres $width $height" == "300 300 2480 3508" ]] ||
  fail "600 dpi pass-through reached the device as ${xres}x${yres} dpi, ${width}x${height}"
(($(num_raw) == 2)) || fail "the 600 dpi pass-through job reached the fake 9100"
wait_for 5 spool_empty "$TMP/spool" || fail "spool not empty after the 600 dpi pass-through job"

# 6b. A state.conf written by the Phase 1 service works unchanged: it keeps
# Phase 1's pass-through (the default), and switches to native on request.
stop_service
mkdir -p "$TMP/state1" "$TMP/spool1"
sed -e "s/@HOST@/127.0.0.1/" -e "s/@PORT@/$FAKE_PORT/" \
  "$ROOT/tests/data/phase1-state.conf" >"$TMP/state1/state.conf"
start_service "$TMP/state1" "$TMP/spool1"
ipptool -q -f "$TMP/page.pwg" -d filetype=image/pwg-raster "$URI" print-job.test ||
  fail "Print-Job to the Phase 1 upgraded service failed"
wait_for 20 has_outputs 3 || fail "upgraded Phase 1 install did not pass through within 20 s"
(($(num_raw) == 2)) || fail "the upgraded install's default job reached the fake 9100"
wait_for 5 spool_empty "$TMP/spool1" || fail "spool not empty after the upgraded install's job"
set_rendering native
ipptool -q -f "$TMP/page.pwg" -d filetype=image/pwg-raster "$URI" print-job.test ||
  fail "native Print-Job to the Phase 1 upgraded service failed"
wait_for 20 has_raw 3 || fail "upgraded Phase 1 install did not print natively within 20 s"
check_hbp "$(ls -t "$TMP"/raw-out/job-*.hbp | head -n 1)" 1
(($(num_output) == 3)) || fail "the upgraded install's native job reached the IPP fake"
wait_for 5 spool_empty "$TMP/spool1" || fail "spool not empty after the upgraded install's native job"

# 7. The real device's mDNS name, when one is configured (warning only).
if [[ -n "${BRJ_DEVICE_HOST:-}" ]] && ! getent hosts "$BRJ_DEVICE_HOST" >/dev/null; then
  echo "WARN: $BRJ_DEVICE_HOST not resolvable — install/enable nss-mdns"
fi

echo "PASS"
