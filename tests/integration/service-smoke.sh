#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Service smoke test: brother-j470 in front of an ippeveprinter fake.
# Usage: service-smoke.sh <brother-j470 binary> <mkpwg binary> <brj binary>
set -euo pipefail

SERVICE=${1:?usage: service-smoke.sh brother-j470 mkpwg brj}
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
MKPWG=${2:?usage: service-smoke.sh brother-j470 mkpwg brj}
BRJ=${3:?usage: service-smoke.sh brother-j470 mkpwg brj}

for tool in ippeveprinter ipptool; do
  if ! command -v "$tool" >/dev/null; then
    echo "SKIP: $tool not in PATH"
    exit 77
  fi
done
if [[ ! -S /run/avahi-daemon/socket ]]; then
  echo "SKIP: ippeveprinter needs a running Avahi"
  exit 77
fi

# Never the same port twice: some are only bound later, so the kernel may
# offer them again. A file, because callers run this in a subshell.
free_port() {
  local port
  while
    port=$(python3 -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1",0)); print(s.getsockname()[1]); s.close()') || exit
    grep -qsx "$port" "$TMP/ports"
  do :; done
  echo "$port" | tee -a "$TMP/ports"
}

TMP=$(mktemp -d)
FAKE_PID=
RAW_PID=
SVC_PID=
SCAN_PID=
DOCUMENT_PID=
HOLDER_PID=
SCAN_PORT=54921
ESCL_PORT=$(free_port)
cleanup() {
  local rc=$?
  # A killed fake's wait returns 143; under set -e that would end cleanup.
  [[ -n $SVC_PID ]] && kill "$SVC_PID" 2>/dev/null && wait "$SVC_PID" 2>/dev/null || true
  [[ -n $DOCUMENT_PID ]] && kill "$DOCUMENT_PID" 2>/dev/null && wait "$DOCUMENT_PID" 2>/dev/null || true
  [[ -n $SCAN_PID ]] && kill "$SCAN_PID" 2>/dev/null && wait "$SCAN_PID" 2>/dev/null || true
  [[ -n $RAW_PID ]] && kill "$RAW_PID" 2>/dev/null && wait "$RAW_PID" 2>/dev/null || true
  [[ -n $FAKE_PID ]] && kill "$FAKE_PID" 2>/dev/null && wait "$FAKE_PID" 2>/dev/null || true
  [[ -n $HOLDER_PID ]] && kill "$HOLDER_PID" 2>/dev/null && wait "$HOLDER_PID" 2>/dev/null || true
  rm -rf "$TMP"
  exit "$rc"
}
trap cleanup EXIT

fail() {
  echo "FAIL: $*"
  echo "--- service log"; cat "$TMP/service.log" 2>/dev/null || true
  echo "--- fake log"; tail -n 40 "$TMP/fake.log" 2>/dev/null || true
  echo "--- fake scanner log"; cat "$TMP/scan.log" 2>/dev/null || true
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

# start_service <state dir> <spool dir> [eSCL on/off]: sets SVC_PID, PORT and URI.
start_service() {
  PORT=$(free_port)
  TMPDIR="$TMP" SNAP_COMMON="$TMP" \
    BRJ_DEVICE_HOST=127.0.0.1 BRJ_DEVICE_IPP_PORT=$FAKE_PORT BRJ_DEVICE_RAW_PORT=$RAW_PORT \
    BRJ_DEVICE_RAW_CLOSE_TIMEOUT_MS=10000 BRJ_DEVICE_SCAN_PORT=$SCAN_PORT BRJ_ESCL_PORT=$ESCL_PORT BRJ_ESCL="${3:-on}" BRJ_BUTTONS=off \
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

expect_start_failure() {
  local port=$1 spool=$2 diagnostic=$3
  local status=0
  TMPDIR="$TMP" SNAP_COMMON="$TMP" BRJ_DEVICE_HOST=127.0.0.1 \
    BRJ_DEVICE_IPP_PORT=$FAKE_PORT BRJ_DEVICE_RAW_PORT=$RAW_PORT \
    BRJ_ESCL=off BRJ_BUTTONS=off BRJ_LISTEN_PORT=$port \
    BRJ_STATE_DIR="$TMP/contender-state" BRJ_SPOOL_DIR="$spool" \
    timeout 8 "$SERVICE" server -o log-file=- >"$TMP/contender.log" 2>&1 || status=$?
  [[ $status == 1 ]] && grep -Fq "$diagnostic" "$TMP/contender.log" ||
    fail "contender using $spool exited $status, expected '$diagnostic': $(cat "$TMP/contender.log")"
}

# Isolate spool ownership from the scanner and listener ports.
OWNED="$TMP/owned-spool"
start_service "$TMP/owner-state" "$OWNED" off
CLI_PRINTERS=$(TMPDIR="$TMP" SNAP_COMMON="$TMP" BRJ_SPOOL_DIR="$OWNED" \
  timeout 8 "$SERVICE" printers) || fail "PAPPL CLI could not reach the running server"
[[ $CLI_PRINTERS == *MFC-J470DW* ]] || fail "PAPPL CLI did not list the running queue"
OTHER_PORT=$(free_port)
[[ $OTHER_PORT != "$PORT" ]] || fail "contender must have a distinct IPP port"
printf 'native spool\n' >"$OWNED/hbp/brj-job-active"
printf 'pass-through spool\n' >"$OWNED/passthru/brj-job-active"
printf 'keep me\n' >"$OWNED/hbp/keep-me"
CLI_DRIVERS=$(TMPDIR="$TMP" SNAP_COMMON="$TMP" BRJ_SPOOL_DIR="$OWNED" \
  BRJ_LISTEN_PORT=$OTHER_PORT timeout 8 "$SERVICE" drivers) ||
  fail "PAPPL CLI could not list drivers with an active spool owner"
[[ $CLI_DRIVERS == *brother_mfcj470dw* ]] || fail "PAPPL CLI did not list the Brother driver"

expect_start_failure "$PORT" "$TMP/same-port-spool" "Unable to listen on localhost:$PORT"
# A port taken on IPv4 alone counts too: PAPPL would settle for ::1.
python3 -c '
import socket, sys, time
s = socket.create_server(("127.0.0.1", 0))
print(s.getsockname()[1], flush=True)
time.sleep(60)' >"$TMP/ipv4-port" &
HOLDER_PID=$!
wait_for 5 test -s "$TMP/ipv4-port" || fail "IPv4 port holder did not start"
IPV4_PORT=$(cat "$TMP/ipv4-port")
expect_start_failure "$IPV4_PORT" "$TMP/ipv4-port-spool" "Unable to listen on localhost:$IPV4_PORT"
kill "$HOLDER_PID" && wait "$HOLDER_PID" 2>/dev/null || true
HOLDER_PID=
expect_start_failure "$OTHER_PORT" "$OWNED" "spool directory '$OWNED' is already owned"
ln -s "$OWNED" "$TMP/root-alias"
expect_start_failure "$OTHER_PORT" "$TMP/root-alias/." "is already owned"
touch "$TMP/invalid-spool"
expect_start_failure "$OTHER_PORT" "$TMP/invalid-spool" "cannot create spool directory '$TMP/invalid-spool'"

mkdir -p "$TMP/aliased-spool/passthru"
touch "$TMP/aliased-spool/passthru/brj-job-before-alias"
ln -s "$OWNED/hbp" "$TMP/aliased-spool/hbp"
expect_start_failure "$OTHER_PORT" "$TMP/aliased-spool" \
  "cannot open spool directory '$TMP/aliased-spool/hbp'"
[[ -f $TMP/aliased-spool/passthru/brj-job-before-alias ]] ||
  fail "contender swept a child before validating the remaining children"

# Move the directory into a second root so its inode is reachable through
# a real child directory, without requiring bind-mount privileges.
mkdir -p "$TMP/moved-spool/passthru"
touch "$TMP/moved-spool/passthru/brj-job-before-conflict"
mv "$OWNED/hbp" "$TMP/moved-spool/hbp"
expect_start_failure "$OTHER_PORT" "$TMP/moved-spool" \
  "spool directory '$TMP/moved-spool/hbp' is already owned"
[[ -f $TMP/moved-spool/passthru/brj-job-before-conflict ]] ||
  fail "contender swept a child before taking the remaining locks"
mv "$TMP/moved-spool/hbp" "$OWNED/hbp"
[[ $(cat "$OWNED/hbp/brj-job-active") == 'native spool' &&
   $(cat "$OWNED/passthru/brj-job-active") == 'pass-through spool' ]] ||
  fail "contender changed the active owner's spool"

# Probe the actual directory locks while the owner is running. This also
# checks PAPPL's jobs directory, which the libbrj sweep never visits.
python3 -I - "$OWNED" <<'PY' || fail "a live spool directory could be locked"
import fcntl
import os
import sys

for child in ("jobs", "passthru", "hbp"):
    fd = os.open(os.path.join(sys.argv[1], child), os.O_RDONLY | os.O_DIRECTORY)
    try:
        fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except BlockingIOError:
        pass
    else:
        sys.exit(f"{child} is unlocked")
    finally:
        os.close(fd)
PY

# Simulate an interrupted job and prove kernel ownership expires on exit.
kill -KILL "$SVC_PID"
wait "$SVC_PID" 2>/dev/null || true
SVC_PID=
start_service "$TMP/contender-state" "$OWNED" off
[[ ! -e $OWNED/hbp/brj-job-active && ! -e $OWNED/passthru/brj-job-active ]] ||
  fail "restart did not sweep the stale spool files"
[[ $(cat "$OWNED/hbp/keep-me") == 'keep me' ]] || fail "restart changed an unrelated file"
stop_service

# 2. Service.
mkdir -p "$TMP/state" "$TMP/spool/passthru" "$TMP/spool/hbp"
# Left behind by a killed service; startup must remove them.
touch "$TMP/spool/passthru/brj-job-stale" "$TMP/spool/hbp/brj-job-stale"
ln -s "$TMP/spool" "$TMP/spool-link"
start_service "$TMP/state" "$TMP/spool-link"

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
grep -q 'printer-resolution-default (resolution) = 600dpi$' <<<"$ATTRS" ||
  fail "fresh queue does not advertise a 600 dpi default"
# With 300 dpi in the list, CUPS would send it for Draft and Normal.
grep -q 'pwg-raster-document-resolution-supported (resolution) = 600dpi$' <<<"$ATTRS" ||
  fail "the queue offers another resolution than 600 dpi"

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
  ATTR keyword requested-attributes media-supported,brother-color-match-supported,brother-color-match-default,brother-quality-supported,brother-quality-default,brother-ink-save-supported,brother-ink-save-default,brother-bidirectional-supported,brother-bidirectional-default,brother-color-mode-supported,brother-slow-drying-supported,brother-two-sided-mode-supported,brother-halftone-supported,brother-halftone-default,brother-transfer-supported,brother-color-enhancement-supported,brother-density-supported,brother-brightness-supported,brother-brightness-default,brother-rendering-supported,brother-rendering-default
  STATUS successful-ok
}
TEST
VATTRS=$(ipptool -tv "$URI" "$TMP/vendor.test")
grep -q 'brother-quality-supported (1setOf keyword) = standard,photographic$' <<<"$VATTRS" &&
  grep -q 'brother-quality-default (keyword) = standard$' <<<"$VATTRS" &&
  grep -q 'brother-ink-save-supported (1setOf keyword) = off,on$' <<<"$VATTRS" &&
  grep -q 'brother-ink-save-default (keyword) = off$' <<<"$VATTRS" &&
  grep -q 'brother-bidirectional-supported (1setOf keyword) = auto,on,off$' <<<"$VATTRS" &&
  grep -q 'brother-color-mode-supported (1setOf keyword) = auto,natural,vivid,none$' <<<"$VATTRS" &&
  grep -q 'brother-slow-drying-supported (1setOf keyword) = off,on$' <<<"$VATTRS" &&
  grep -q 'brother-two-sided-mode-supported (1setOf keyword) = normal,1,2$' <<<"$VATTRS" &&
  grep -q 'brother-bidirectional-default (keyword) = auto$' <<<"$VATTRS" &&
  grep -q 'brother-halftone-supported (1setOf keyword) = diffusion,dither$' <<<"$VATTRS" &&
  grep -q 'brother-halftone-default (keyword) = diffusion$' <<<"$VATTRS" &&
  grep -q 'brother-transfer-supported (1setOf keyword) = quality,speed$' <<<"$VATTRS" &&
  grep -q 'brother-color-enhancement-supported (1setOf keyword) = off,on$' <<<"$VATTRS" &&
  grep -q 'brother-density-supported (rangeOfInteger) = -2-2$' <<<"$VATTRS" &&
  grep -q 'brother-brightness-supported (rangeOfInteger) = -20-20$' <<<"$VATTRS" &&
  grep -q 'brother-brightness-default (integer) = 0$' <<<"$VATTRS" &&
  grep -q 'brother-color-match-supported (1setOf keyword) = windows,printer$' <<<"$VATTRS" &&
  grep -q 'brother-color-match-default (keyword) = windows$' <<<"$VATTRS" &&
  grep -q 'brother-rendering-supported (1setOf keyword) = native,printer,auto$' <<<"$VATTRS" &&
  grep -q 'brother-rendering-default (keyword) = native$' <<<"$VATTRS" ||
  fail "vendor attributes wrong: $VATTRS"
[[ -s $TMP/state/state.conf ]] || fail "state.conf was not written on first start"
[[ ! -e $TMP/spool/passthru/brj-job-stale ]] || fail "stale pass-through spool file was not removed"
[[ ! -e $TMP/spool/hbp/brj-job-stale ]] || fail "stale HBP spool file was not removed"

num_files() { local f=("$1"/$2); [[ -e ${f[0]} ]] && echo ${#f[@]} || echo 0; }
num_output() { num_files "$TMP/fake-out" '*'; }
num_raw() { num_files "$TMP/raw-out" 'job-*.hbp'; }
# not_announced <uri>: the printer has no DNS-SD name, so CUPS adds no
# automatic duplicate of the user's queue.
not_announced() {
  sed 's/requested-attributes .*/requested-attributes printer-dns-sd-name/' \
    "$TMP/vendor.test" >"$TMP/dnssd.test"
  ipptool -tv "$1" "$TMP/dnssd.test" | grep -Eq '^ *printer-dns-sd-name \(name[A-Za-z]*\) = *$' ||
    fail "$1 is announced over DNS-SD"
}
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

# set_rendering native|printer|auto: Set-Printer-Attributes brother-rendering-default.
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

cat >"$TMP/job-attrs.test" <<'TEST'
{
  OPERATION Get-Job-Attributes
  GROUP operation-attributes-tag
  ATTR charset attributes-charset utf-8
  ATTR language attributes-natural-language en
  ATTR uri printer-uri $uri
  ATTR integer job-id $job_id
  STATUS successful-ok
}
TEST
# submit <file> <test> [ipptool option]: Print-Job; sets JOB_ID from the
# IPP response.
submit() {
  local out
  out=$(ipptool -tv -T 60 ${3:+"$3"} -f "$1" -d filetype=image/pwg-raster "$URI" "$2") ||
    fail "Print-Job with $2 failed: $out"
  JOB_ID=$(awk '/job-id \(integer\) = / {print $NF; exit}' <<<"$out")
  [[ $JOB_ID =~ ^[0-9]+$ ]] || fail "Print-Job with $2 returned no job ID: $out"
}
# job_status <job-id>: sets STATE and MESSAGE from Get-Job-Attributes.
job_status() {
  local out
  out=$(ipptool -tv -d job_id="$1" "$URI" "$TMP/job-attrs.test") ||
    fail "Get-Job-Attributes for job $1 failed: $out"
  STATE=$(sed -n 's/^ *job-state (enum) = //p' <<<"$out")
  MESSAGE=$(sed -n 's/^ *job-state-message ([^)]*) = //p' <<<"$out")
}
# job_test <file> <extra attribute lines...>: print-job.test plus attributes.
job_test() {
  local out=$1; shift
  awk -v extra="$(printf '    %s\n' "$@")" \
    '{ print } /ATTR integer copies 1/ { print extra }' "$PRINT_TEST" >"$out"
}
PRINT_TEST="$(dirname "$(command -v ipptool)")/../share/cups/ipptool/print-job.test"

# 4. A fresh queue prints the default job natively.
# Print jobs must still use the directories opened and locked at startup.
ln -sfn "$TMP/invalid-spool" "$TMP/spool-link"
"$MKPWG" "$TMP/page.pwg"
submit "$TMP/page.pwg" "$PRINT_TEST"
# A plain native job changes nothing it was asked for: only the handoff note.
job_status "$JOB_ID"
[[ $MESSAGE == 'Sent to the printer. Check the device for physical completion.' ]] ||
  fail "plain native job message is '$MESSAGE'"
wait_for 20 has_raw 1 || fail "no HBP job reached the fake 9100 within 20 s"
check_hbp "$TMP/raw-out/job-2.hbp" 1
(($(num_output) == 0)) || fail "the fresh default job also reached the IPP fake"
# The driver asked the printer for its head data first, and kept the answer.
grep -q '^head data: 54 queries$' "$TMP/raw.log" || fail "no print head query"
HEAD_FILE=$(echo "$TMP"/state/head-*.pjl)
[[ $(stat -c %a "$HEAD_FILE") == 600 ]] || fail "print head data was not saved privately"
# The service prints what the tool writes, which test_windows_exact.py checks.
"$BRJ" hbp "$TMP/page.pwg" "$TMP/tool.hbp" -o "head=$HEAD_FILE" >/dev/null ||
  fail "brj hbp failed"
cmp "$TMP/tool.hbp" "$TMP/raw-out/job-2.hbp" ||
  fail "the service and brj hbp encode the same page differently"
wait_for 5 spool_empty "$TMP/spool" || fail "spool not empty after the native job"

# An explicit printer job overrides the fresh queue's native default.
job_test "$TMP/printer.test" 'ATTR keyword brother-rendering printer'
submit "$TMP/page.pwg" "$TMP/printer.test"
wait_for 20 has_outputs 1 || fail "the printer job did not reach the IPP fake"
wait_for 5 spool_empty "$TMP/spool" || fail "spool not empty after the printer job"
(($(num_raw) == 1)) || fail "the printer job reached the fake 9100"
ln -sfn "$TMP/spool" "$TMP/spool-link"

# 4b. PAPPL streams PWG raster and pads or skips a page cut short, so the
# driver must refuse to send a job whose last page is incomplete.
"$MKPWG" "$TMP/two.pwg" 2
python3 -I - "$TMP/page.pwg" "$TMP/two.pwg" "$TMP/cut.pwg" <<'PY'
import os, sys
one, two, out = sys.argv[1:]
page = os.path.getsize(one) - 4 - 1796      # sync word, then header + data
size = 4 + 2 * (1796 + page)
assert os.path.getsize(two) == size, (os.path.getsize(two), size)
data = open(two, "rb").read(4 + 1796 + page + 1796 + page // 2)
open(out, "wb").write(data)
PY
for route in native printer; do
  job_test "$TMP/cut-$route.test" "ATTR keyword brother-rendering $route"
  outputs=$(num_output) raws=$(num_raw)
  # Content-Length: with chunking PAPPL waits out its HTTP timeout for the
  # rest of the page before the driver sees it.
  submit "$TMP/cut.pwg" "$TMP/cut-$route.test" -L
  job_status "$JOB_ID"
  [[ $STATE == aborted ]] || fail "truncated $route job ended '$STATE' ($MESSAGE)"
  [[ $MESSAGE != *'Sent to the printer'* ]] ||
    fail "truncated $route job reported delivery: $MESSAGE"
  (($(num_output) == outputs && $(num_raw) == raws)) ||
    fail "truncated $route job reached a device"
  wait_for 5 spool_empty "$TMP/spool" || fail "spool not empty after the truncated $route job"
done

# 5. PAPPL does not repeat PWG raster pages per copy; the HBP job must.
set_rendering native
"$MKPWG" "$TMP/two.pwg" 2
sed 's/ATTR integer copies 1/ATTR integer copies 2/' \
  "$PRINT_TEST" >"$TMP/copies2.test"
ipptool -q -f "$TMP/two.pwg" -d filetype=image/pwg-raster "$URI" "$TMP/copies2.test" ||
  fail "Print-Job copies=2 to the service failed"
wait_for 20 has_raw 2 || fail "copies=2 job did not reach the fake 9100 within 20 s"
check_hbp "$TMP/raw-out/job-3.hbp" 4
wait_for 5 spool_empty "$TMP/spool" || fail "spool not empty after the copies job"

# 6. An explicit printer job overrides the native default and forwards copies.
sed '/ATTR integer copies 2/a\    ATTR keyword brother-rendering printer' \
  "$TMP/copies2.test" >"$TMP/printer.test"
ipptool -q -f "$TMP/two.pwg" -d filetype=image/pwg-raster "$URI" "$TMP/printer.test" ||
  fail "explicit pass-through Print-Job failed"
wait_for 20 has_outputs 2 || fail "pass-through job did not reach the IPP fake within 20 s"
grep -q '^ *copies (integer) 2$' "$TMP/fake.log" ||
  fail "copies=2 was not passed to the device"
(($(num_raw) == 2)) || fail "the pass-through job also reached the fake 9100"
wait_for 5 spool_empty "$TMP/spool" || fail "spool not empty after the pass-through job"
# The device takes 300 dpi PWG only; a 600 dpi job is passed on halved.
set_rendering printer
"$MKPWG" "$TMP/page600.pwg" 1 600
submit "$TMP/page600.pwg" "$PRINT_TEST"
job_status "$JOB_ID"
# Every job from CUPS is 600 dpi, so only the log says so.
[[ $MESSAGE != *'600 dpi'* ]] && grep -q 'Reducing 600 dpi to 300 dpi' "$TMP/service.log" ||
  fail "600 dpi pass-through job message is '$MESSAGE'"
wait_for 20 has_outputs 3 || fail "600 dpi pass-through job did not reach the IPP fake within 20 s"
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
# A wide page is turned before it is halved: same pixels after the PWG header.
cp "$newest" "$TMP/upright.pwg"
"$MKPWG" "$TMP/wide600.urf" 1 600 landscape
ipptool -q -T 60 -f "$TMP/wide600.urf" -d filetype=image/urf "$URI" "$PRINT_TEST" ||
  fail "passing through a landscape URF failed"
wait_for 20 has_outputs 4 || fail "the landscape URF did not reach the IPP fake"
wait_for 5 spool_empty "$TMP/spool" || fail "spool not empty after the landscape pass-through job"
newest=$(ls -t "$TMP"/fake-out/* | head -n 1)
cmp -i 1800 "$TMP/upright.pwg" "$newest" || fail "passed-through landscape URF differs from the upright page"
cmp -n 8 -i 376 "$TMP/upright.pwg" "$newest" || fail "passed-through landscape URF has another size"
rm "$newest"

# 6a. Pass-through maps matte to the device's inkjet type and cannot apply
# draft or ink-save. The device gets the effective options; the queue says so.
job_test "$TMP/substitute.test" 'ATTR enum print-quality 3' \
  'ATTR keyword brother-ink-save on' \
  'ATTR collection media-col { MEMBER keyword media-type photographic-matte }'
FAKE_LINES=$(wc -l <"$TMP/fake.log")
submit "$TMP/page.pwg" "$TMP/substitute.test"
job_status "$JOB_ID"
[[ $MESSAGE == 'Sent to the printer. Changes: The printer'"'"'s own rendering has no photographic-matte; using stationery-inkjet. Ignored by the printer'"'"'s own rendering: ink-save, draft quality (printing normal).' ]] ||
  fail "substituted pass-through job message is '$MESSAGE'"
wait_for 20 has_outputs 4 || fail "substituted pass-through job did not reach the IPP fake"
FORWARDED=$(tail -n +"$((FAKE_LINES + 1))" "$TMP/fake.log")
grep -q 'media-type=stationery-inkjet' <<<"$FORWARDED" &&
  grep -q '^ *print-quality (enum) normal$' <<<"$FORWARDED" ||
  fail "the device did not get media-type stationery-inkjet and normal quality: $FORWARDED"
! grep -q 'photographic-matte\|brother-ink-save\|print-quality (enum) draft' <<<"$FORWARDED" ||
  fail "a requested-only option reached the device: $FORWARDED"
(($(num_raw) == 2)) || fail "the substituted pass-through job reached the fake 9100"
wait_for 5 spool_empty "$TMP/spool" || fail "spool not empty after the substituted pass-through job"

# 6b. A second printer keeps its own saved defaults: CUPS forwards no vendor
# options, so this is how a print dialog reaches native and ink-save.
cli() { TMPDIR="$TMP" SNAP_COMMON="$TMP" timeout 15 "$SERVICE" "$@"; }
cli add -d Second -m brother_mfcj470dw -v "brj-ipp://127.0.0.1:$FAKE_PORT/ipp/print" ||
  fail "could not add a second printer"
cli modify -d Second -o brother-rendering=native -o brother-ink-save=on -o brother-halftone=dither ||
  fail "could not set the second printer's defaults"
VATTRS=$(ipptool -tv "$URI/Second" "$TMP/vendor.test")
grep -q 'brother-halftone-default (keyword) = dither$' <<<"$VATTRS" &&
  grep -q 'brother-ink-save-default (keyword) = on$' <<<"$VATTRS" &&
  grep -q 'brother-rendering-default (keyword) = native$' <<<"$VATTRS" ||
  fail "the second printer's defaults were not set: $VATTRS"
VATTRS=$(ipptool -tv "$URI" "$TMP/vendor.test")
grep -q 'brother-rendering-default (keyword) = printer$' <<<"$VATTRS" ||
  fail "the second printer changed the first one's defaults: $VATTRS"
not_announced "$URI"
not_announced "$URI/Second"
OUTPUTS=$(num_output)
ipptool -q -f "$TMP/page.pwg" -d filetype=image/pwg-raster "$URI/Second" print-job.test ||
  fail "Print-Job to the second printer failed"
wait_for 20 has_raw 3 || fail "the second printer did not print natively within 20 s"
(($(num_output) == OUTPUTS)) || fail "the second printer's job reached the IPP fake"
SECOND=$(ls -t "$TMP"/raw-out/job-*.hbp | head -n 1)
check_hbp "$SECOND" 1
"$BRJ" hbp "$TMP/page.pwg" "$TMP/dither.hbp" -o "head=$HEAD_FILE" \
  -o brother-ink-save=on -o brother-halftone=dither >/dev/null
cmp "$TMP/dither.hbp" "$SECOND" || fail "saved halftone and ink-save differ from CLI"
rm "$SECOND"
wait_for 5 spool_empty "$TMP/spool" || fail "spool not empty after the second printer's job"

# Explicit job attributes on the original queue, including IPP Draft.
job_test "$TMP/dither.test" 'ATTR keyword brother-rendering native' \
  'ATTR keyword brother-halftone dither' 'ATTR enum print-quality 3'
submit "$TMP/page.pwg" "$TMP/dither.test"
wait_for 20 has_raw 3 || fail "Draft dither missed the raw sink"
newest=$(ls -t "$TMP"/raw-out/job-*.hbp | head -n 1)
"$BRJ" hbp "$TMP/page.pwg" "$TMP/dither.hbp" -o "head=$HEAD_FILE" \
  -o print-quality=draft -o brother-halftone=dither >/dev/null
cmp "$TMP/dither.hbp" "$newest" || fail "explicit Draft dither differs from CLI"
rm "$newest"

# CUPS can send a landscape PDF at actual size as a wide URF page.
# Turning it back to the feed direction must preserve every pixel.
"$MKPWG" "$TMP/wide.urf" 1 300 landscape
ipptool -q -T 60 -f "$TMP/wide.urf" -d filetype=image/urf "$URI" "$TMP/dither.test" ||
  fail "printing landscape URF failed"
wait_for 20 has_raw 3 || fail "landscape URF missed the raw sink"
newest=$(ls -t "$TMP"/raw-out/job-*.hbp | head -n 1)
cmp "$TMP/dither.hbp" "$newest" || fail "landscape URF differs from pre-rotated PWG"
rm "$newest"
# Colour enhancement must know that the driver turned the page: CUPS sends no
# orientation with such a job.
job_test "$TMP/wide.test" 'ATTR keyword brother-rendering native' \
  'ATTR keyword brother-color-enhancement on'
ipptool -q -T 60 -f "$TMP/wide.urf" -d filetype=image/urf "$URI" "$TMP/wide.test" ||
  fail "printing an enhanced landscape URF failed"
wait_for 20 has_raw 3 || fail "enhanced landscape URF missed the raw sink"
newest=$(ls -t "$TMP"/raw-out/job-*.hbp | head -n 1)
for turned in true false; do
  "$BRJ" hbp "$TMP/page.pwg" "$TMP/wide-$turned.hbp" -o "head=$HEAD_FILE" \
    -o brother-color-enhancement=on -o landscape=$turned >/dev/null || fail "brj hbp failed"
done
cmp "$TMP/wide-true.hbp" "$newest" || fail "enhanced landscape URF differs from brj hbp"
! cmp -s "$TMP/wide-true.hbp" "$TMP/wide-false.hbp" || fail "the enhanced landscape page proves nothing"
rm "$newest"

# 6c. Deleted printers give up their status slots (MAX_SLOTS in driver.c is
# 8, two are in use), so a printer added after many others still gets one.
for i in 1 2 3 4 5 6 7; do
  cli add -d "Temp$i" -m brother_mfcj470dw -v "brj-ipp://127.0.0.1:$FAKE_PORT/ipp/print" ||
    fail "could not add printer Temp$i"
  # Asking for its attributes also asks for a status query.
  ipptool -q "$URI/Temp$i" "$TMP/ping.test" || fail "Temp$i did not answer"
  wait_for 10 grep -q "\[Printer Temp$i\] Device reachable" "$TMP/service.log" ||
    fail "printer Temp$i got no device status"
  cli delete -d "Temp$i" || fail "could not delete printer Temp$i"
  # Let the status timer (every second) notice.
  sleep 2.5
done

# 6d. auto picks the way from what a print dialog sends and logs why. The
# rules are in tests/test_rendering.c; here one job goes each way.
# auto_job <native|printer> <reason> <extra attribute lines...>
auto_job() {
  local way=$1 reason=$2 outputs raws log
  shift 2
  outputs=$(num_output) raws=$(num_raw)
  log=$(wc -l <"$TMP/service.log")
  job_test "$TMP/auto.test" "$@"
  submit "$TMP/page.pwg" "$TMP/auto.test"
  if [[ $way == native ]]; then
    wait_for 20 has_raw $((raws + 1)) || fail "auto did not print natively: $*"
    (($(num_output) == outputs)) || fail "auto native job reached the IPP fake: $*"
    rm "$(ls -t "$TMP"/raw-out/job-*.hbp | head -n 1)"
  else
    wait_for 20 has_outputs $((outputs + 1)) || fail "auto did not use the printer: $*"
    (($(num_raw) == raws)) || fail "auto printer job reached the fake 9100: $*"
    rm "$(ls -t "$TMP"/fake-out/* | head -n 1)"
  fi
  wait_for 5 spool_empty "$TMP/spool" || fail "spool not empty after an auto job"
  tail -n +"$((log + 1))" "$TMP/service.log" |
    grep -Fq "brother-rendering=auto: $way ($reason)." ||
    fail "auto did not log '$way ($reason)'"
}
GLOSSY='ATTR collection media-col { MEMBER keyword media-type photographic-glossy }'
set_rendering auto
auto_job native 'plain paper' 'ATTR enum print-quality 4' 'ATTR keyword brother-halftone dither'
auto_job printer 'glossy photo paper' "$GLOSSY" 'ATTR keyword brother-halftone dither'
grep -Fq 'Ignored by the printer' "$TMP/service.log" && grep -Fq 'rendering: dither.' "$TMP/service.log" ||
  fail "pass-through ignored dither without a notice"
auto_job native 'ink-save' "$GLOSSY" 'ATTR keyword brother-ink-save on'
# The job's own choice beats the saved auto, and auto works per job.
job_test "$TMP/auto-printer.test" 'ATTR keyword brother-rendering printer'
OUTPUTS=$(num_output)
submit "$TMP/page.pwg" "$TMP/auto-printer.test"
wait_for 20 has_outputs $((OUTPUTS + 1)) || fail "explicit printer did not override auto"
rm "$(ls -t "$TMP"/fake-out/* | head -n 1)"
set_rendering printer
auto_job native 'plain paper' 'ATTR keyword brother-rendering auto'

# The printer's own rendering has no Legal: such a job prints natively anyway.
RAWS=$(num_raw) OUTPUTS=$(num_output)
job_test "$TMP/legal.test" 'ATTR keyword brother-rendering printer' \
  'ATTR keyword media na_legal_8.5x14in'
submit "$TMP/page.pwg" "$TMP/legal.test"
wait_for 20 has_raw $((RAWS + 1)) || fail "a Legal job did not print natively"
(($(num_output) == OUTPUTS)) || fail "a Legal job reached the IPP fake"
job_status "$JOB_ID"
[[ $MESSAGE == *'na_legal_8.5x14in'* ]] || fail "Legal job message is '$MESSAGE'"
rm "$(ls -t "$TMP"/raw-out/job-*.hbp | head -n 1)"

# A custom size goes to the native encoder with its width. PAPPL reports one
# that is too large and prints on the default paper.
VATTRS=$(ipptool -tv "$URI" "$TMP/vendor.test")
grep -q 'media-supported .*custom_min_88.9x127mm' <<<"$VATTRS" &&
  grep -q 'media-supported .*custom_max_215.9x355.6mm' <<<"$VATTRS" ||
  fail "custom sizes are not offered: $VATTRS"
# CUPS sends custom sizes as dimensions; PAPPL takes no custom media keyword.
custom_job() { # custom_job OUT WIDTH LENGTH, hundredths of a millimetre
  job_test "$1" 'ATTR keyword brother-rendering native' \
    "ATTR collection media-col { MEMBER collection media-size { MEMBER integer x-dimension $2 MEMBER integer y-dimension $3 } }"
}
RAWS=$(num_raw)
custom_job "$TMP/custom.test" 10000 15000
submit "$TMP/page.pwg" "$TMP/custom.test"
wait_for 20 has_raw $((RAWS + 1)) || fail "a custom size did not print natively"
newest=$(ls -t "$TMP"/raw-out/job-*.hbp | head -n 1)
LC_ALL=C grep -aqP 's\xff\x62\x01S' "$newest" || fail "the custom width is not in the job"
rm "$newest"
"$BRJ" hbp "$TMP/page.pwg" "$TMP/custom-big.hbp" -o media=custom_t_300x400mm 2>/dev/null &&
  fail "brj hbp took a size the printer can't"
custom_job "$TMP/custom-big.test" 30000 40000
BIG=$(ipptool -tv -f "$TMP/page.pwg" -d filetype=image/pwg-raster "$URI" "$TMP/custom-big.test") ||
  fail "a job with a size too large failed: $BIG"
[[ $BIG == *'Ignoring unsupported media-col'* ]] || fail "a size too large was not reported: $BIG"
wait_for 20 has_raw $((RAWS + 1)) || fail "a job with a size too large did not print"
newest=$(ls -t "$TMP"/raw-out/job-*.hbp | head -n 1)
LC_ALL=C grep -aqP 'T\x01s\x01S' "$newest" || fail "a size too large did not print on A4"
rm "$newest"

# PAPPL renders a picture again for every copy, always as page 0. The printer
# must get each copy once, and two-sided ones as sheets with the picture in front.
python3 -I - "$TMP/dot.png" <<'PY'
import struct, sys, zlib
def chunk(t, d):
    return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
rows = b"".join(b"\0" + bytes([20, 90, 200]) * 32 for _ in range(32))
open(sys.argv[1], "wb").write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(
    ">IIBBBBB", 32, 32, 8, 2, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))
PY
# picture_job SIDES COPIES PAGES: PAGES is what the printer must get.
picture_job() {
  job_test "$TMP/picture.test" 'ATTR keyword brother-rendering native' \
    "ATTR keyword sides $1"
  sed -i "s/ATTR integer copies 1/ATTR integer copies $2/" "$TMP/picture.test"
  ipptool -q -T 60 -f "$TMP/dot.png" -d filetype=image/png "$URI" "$TMP/picture.test" ||
    fail "printing a picture failed"
  wait_for 30 has_raw $((RAWS + 1)) || fail "the picture did not reach the fake 9100"
  newest=$(ls -t "$TMP"/raw-out/job-*.hbp | head -n 1)
  check_hbp "$newest" "$3"
  rm "$newest"
  wait_for 5 spool_empty "$TMP/spool" || fail "spool not empty after the picture"
}
picture_job one-sided 1 1
picture_job one-sided 3 3
picture_job two-sided-long-edge 2 4
picture_job two-sided-long-edge 3 6

# The printer's own rendering gets the picture once and makes the copies, or
# two-sided ones would share a sheet.
OUTPUTS=$(num_output)
job_test "$TMP/picture.test" 'ATTR keyword brother-rendering printer' \
  'ATTR keyword sides two-sided-long-edge'
sed -i 's/ATTR integer copies 1/ATTR integer copies 7/' "$TMP/picture.test"
ipptool -q -T 60 -f "$TMP/dot.png" -d filetype=image/png "$URI" "$TMP/picture.test" ||
  fail "passing through a picture failed"
wait_for 30 has_outputs $((OUTPUTS + 1)) || fail "the picture did not reach the IPP fake"
wait_for 5 spool_empty "$TMP/spool" || fail "spool not empty after the passed-through picture"
newest=$(ls -t "$TMP"/fake-out/* | head -n 1)
PAGES=$(LC_ALL=C grep -ao 'PwgRaster' "$newest" | wc -l)
((PAGES == 1)) || fail "the device got $PAGES pages of a picture, not 1"
grep -q '^ *copies (integer) 7$' "$TMP/fake.log" || fail "the picture's copies were not passed on"
rm "$newest"

# PAPPL turns a landscape picture before the driver sees the job. Colour
# enhancement must know: Windows measures other pixels of a turned page.
python3 -I - "$TMP/land.png" "$TMP/turned.pwg" <<'PY'
import struct, sys, zlib
W, H = 3496, 2480  # A6 at 600 dpi, so that nothing is scaled
def chunk(t, d):
    return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
cols = [bytes([40 + x * 190 // W, 230 - x * 150 // W, 60 + x % 160]) for x in range(W)]
rows = (b"\0" + b"".join(cols)) * H
open(sys.argv[1], "wb").write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(
    ">IIBBBBB", W, H, 8, 2, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(rows, 1)) + chunk(b"IEND", b""))
head = bytearray(1796)
head[:9] = b"PwgRaster"
for at, values in ((276, (600, 600)), (340, (1,)), (352, (298, 420)), (372, (H, W)),
                   (384, (8, 24, 3 * H, 0, 19)), (420, (3,))):
    struct.pack_into(f">{len(values)}I", head, at, *values)
with open(sys.argv[2], "wb") as f:
    f.write(b"RaS2" + head)
    for c in reversed(cols):
        f.write(b"\0" + (b"\x7f" + c) * (H // 128) + bytes([H % 128 - 1]) + c)
PY
# landscape_job ORIENTATION: '' leaves the turn to PAPPL.
landscape_job() {
  job_test "$TMP/land.test" 'ATTR keyword brother-rendering native' \
    'ATTR keyword media iso_a6_105x148mm' 'ATTR keyword print-scaling fill' \
    'ATTR keyword brother-color-enhancement on' ${1:+"ATTR enum orientation-requested $1"}
  ipptool -q -T 60 -f "$TMP/land.png" -d filetype=image/png "$URI" "$TMP/land.test" ||
    fail "printing a landscape picture failed"
  wait_for 30 has_raw $((RAWS + 1)) || fail "the landscape picture did not reach the fake 9100"
  newest=$(ls -t "$TMP"/raw-out/job-*.hbp | head -n 1)
  "$BRJ" hbp "$TMP/turned.pwg" "$TMP/turned.hbp" -o "head=$HEAD_FILE" \
    -o media=iso_a6_105x148mm -o brother-color-enhancement=on -o landscape=true >/dev/null ||
    fail "brj hbp failed on the turned page"
  cmp "$TMP/turned.hbp" "$newest" || fail "landscape picture (orientation '$1') differs from brj hbp"
  rm "$newest"
  wait_for 5 spool_empty "$TMP/spool" || fail "spool not empty after the landscape picture"
}
landscape_job ''
cp "$TMP/turned.hbp" "$TMP/landscape.hbp"
landscape_job 4
"$BRJ" hbp "$TMP/turned.pwg" "$TMP/turned.hbp" -o "head=$HEAD_FILE" \
  -o media=iso_a6_105x148mm -o brother-color-enhancement=on >/dev/null || fail "brj hbp failed"
! cmp -s "$TMP/turned.hbp" "$TMP/landscape.hbp" || fail "the landscape test page proves nothing"

# Phones send URF once and ask for the copies.
"$MKPWG" "$TMP/two.urf" 2
job_test "$TMP/urf.test" 'ATTR keyword brother-rendering native'
sed -i 's/ATTR integer copies 1/ATTR integer copies 3/' "$TMP/urf.test"
ipptool -q -T 60 -f "$TMP/two.urf" -d filetype=image/urf "$URI" "$TMP/urf.test" ||
  fail "printing URF failed"
wait_for 30 has_raw $((RAWS + 1)) || fail "the URF job did not reach the fake 9100"
newest=$(ls -t "$TMP"/raw-out/job-*.hbp | head -n 1)
check_hbp "$newest" 6
rm "$newest"
wait_for 5 spool_empty "$TMP/spool" || fail "spool not empty after the URF job"

# Colour enhancement takes numbers, from the job and from the saved defaults.
cli modify -d Second -o brother-brightness=-7 -o brother-red=4 ||
  fail "could not set the second printer's colour defaults"
job_test "$TMP/enhance.test" 'ATTR keyword brother-color-enhancement on' \
  'ATTR integer brother-red -3' 'ATTR integer brother-density 1'
ipptool -q -f "$TMP/page.pwg" -d filetype=image/pwg-raster "$URI/Second" "$TMP/enhance.test" ||
  fail "a job with colour enhancement was refused"
wait_for 20 has_raw $((RAWS + 1)) || fail "the enhanced job did not reach the fake 9100"
rm "$(ls -t "$TMP"/raw-out/job-*.hbp | head -n 1)"
wait_for 5 spool_empty "$TMP/spool" || fail "spool not empty after the enhanced job"
grep -Fq 'Colour enhancement: density 1, white-balance 0, brightness -7, contrast 0, red -3, green 0, blue 0.' \
  "$TMP/service.log" || fail "the job did not use its colour enhancement values"

# Speed transfer sends photo pages as JPEG.
job_test "$TMP/speed.test" 'ATTR keyword brother-transfer speed' "$GLOSSY"
ipptool -q -f "$TMP/page.pwg" -d filetype=image/pwg-raster "$URI/Second" "$TMP/speed.test" ||
  fail "a job with speed transfer was refused"
wait_for 20 has_raw $((RAWS + 1)) || fail "the speed job did not reach the fake 9100"
wait_for 5 spool_empty "$TMP/spool" || fail "spool not empty after the speed job"
newest=$(ls -t "$TMP"/raw-out/job-*.hbp | head -n 1)
grep -aq JFIF "$newest" || fail "speed transfer did not send a JPEG"
rm "$newest"

# 6e. A state.conf written by the earliest, pass-through-only service works
# unchanged: with no choice saved it prints natively, and by the printer on request.
stop_service
mkdir -p "$TMP/state1" "$TMP/spool1"
sed -e "s/@HOST@/127.0.0.1/" -e "s/@PORT@/$FAKE_PORT/" \
  "$ROOT/tests/data/passthru-only-state.conf" >"$TMP/state1/state.conf"
grep -qi '^printer-resolution-default 300x300dpi$' "$TMP/state1/state.conf" ||
  fail "the old state.conf no longer has a 300 dpi default"
start_service "$TMP/state1" "$TMP/spool1"
# The default of old versions is no longer offered.
cat >"$TMP/resolution.test" <<'TEST'
{
  OPERATION Get-Printer-Attributes
  GROUP operation-attributes-tag
  ATTR charset attributes-charset utf-8
  ATTR language attributes-natural-language en
  ATTR uri printer-uri $uri
  ATTR keyword requested-attributes printer-resolution-default
  STATUS successful-ok
  EXPECT printer-resolution-default OF-TYPE resolution WITH-VALUE 600dpi
}
TEST
ipptool -q "$URI" "$TMP/resolution.test" || fail "the saved 300 dpi default was not moved to 600 dpi"
not_announced "$URI"
ipptool -q -f "$TMP/page.pwg" -d filetype=image/pwg-raster "$URI" print-job.test ||
  fail "Print-Job to the upgraded service failed"
wait_for 20 has_raw 3 || fail "upgraded install did not print natively within 20 s"
check_hbp "$(ls -t "$TMP"/raw-out/job-*.hbp | head -n 1)" 1
(($(num_output) == 4)) || fail "the upgraded install's default job reached the IPP fake"
wait_for 5 spool_empty "$TMP/spool1" || fail "spool not empty after the upgraded install's job"
set_rendering printer
ipptool -q -f "$TMP/page.pwg" -d filetype=image/pwg-raster "$URI" print-job.test ||
  fail "pass-through Print-Job to the upgraded service failed"
wait_for 20 has_outputs 5 || fail "upgraded install did not pass through within 20 s"
(($(num_raw) == 3)) || fail "the upgraded install's pass-through job reached the fake 9100"
wait_for 5 spool_empty "$TMP/spool1" || fail "spool not empty after the upgraded install's pass-through job"
set_rendering native

# 7. The real device's mDNS name, when one is configured (warning only).
if [[ -n "${BRJ_DEVICE_HOST:-}" ]] && ! getent hosts "$BRJ_DEVICE_HOST" >/dev/null; then
  echo "WARN: $BRJ_DEVICE_HOST not resolvable — install/enable nss-mdns"
fi

# 8. Native printing waits until the eSCL scanner releases the device.
if command -v curl >/dev/null; then
  cli modify -d "$(cli default | head -n 1)" -o brother-brightness=-7 ||
    fail "could not set the printer's brightness default"
  stop_service
  SCAN_PORT=$(free_port)
  ESCL_PORT=$(free_port)
  python3 -I "$HERE/fake54921.py" --port "$SCAN_PORT" synth --rows 400 --row-delay-ms 50 \
    --last-row-marker "$TMP/scan-last-row" >"$TMP/scan.log" 2>&1 &
  SCAN_PID=$!
  wait_for 5 grep -q '^listening ' "$TMP/scan.log" || fail "fake scanner did not come up"
  start_service "$TMP/state1" "$TMP/spool1"
  VATTRS=$(ipptool -tv "$URI" "$TMP/vendor.test")
  grep -q 'brother-rendering-default (keyword) = native$' <<<"$VATTRS" ||
    fail "saved native rendering preference did not survive service restart"
  grep -q 'brother-brightness-default (integer) = -7$' <<<"$VATTRS" ||
    fail "saved brightness did not survive service restart: $VATTRS"

  cat >"$TMP/scan.xml" <<'XML'
<scan:ScanSettings
    xmlns:scan="http://schemas.hp.com/imaging/escl/2011/05/03"
    xmlns:pwg="http://www.pwg.org/schemas/2010/12/sm">
  <pwg:InputSource>Platen</pwg:InputSource>
  <scan:ColorMode>Grayscale8</scan:ColorMode>
  <scan:XResolution>300</scan:XResolution>
  <scan:YResolution>300</scan:YResolution>
  <pwg:DocumentFormat>image/png</pwg:DocumentFormat>
</scan:ScanSettings>
XML
  curl --noproxy '*' -fsS --max-time 30 -D "$TMP/scan.headers" -o /dev/null \
    -H 'Content-Type: text/xml' --data-binary @"$TMP/scan.xml" \
    "http://127.0.0.1:$ESCL_PORT/eSCL/ScanJobs" || fail "POST ScanJobs failed"
  LOCATION=$(awk 'tolower($1) == "location:" { sub(/\r$/, "", $2); print $2 }' "$TMP/scan.headers")
  [[ $LOCATION == "http://127.0.0.1:$ESCL_PORT/eSCL/ScanJobs/"* ]] ||
    fail "POST ScanJobs did not return a local job Location"

  (
    curl --noproxy '*' -fsS --max-time 60 -o "$TMP/scan.png" "$LOCATION/NextDocument" &&
      touch "$TMP/scan-returned"
  ) &
  DOCUMENT_PID=$!
  # Let the scan reach the device before the print, so the wait is the
  # thing under test rather than a race with job start-up.
  wait_for 10 grep -q 'received X' "$TMP/scan.log" ||
    fail "the scan did not start before the print"
  ipptool -q -f "$TMP/page.pwg" -d filetype=image/pwg-raster "$URI" print-job.test ||
    fail "Print-Job during a scan failed"
  wait "$DOCUMENT_PID" || fail "NextDocument failed"
  DOCUMENT_PID=
  wait_for 20 has_raw 4 || fail "native print did not resume after the scan"
  OUTPUT=$(ls -t "$TMP"/raw-out/job-*.hbp | head -n 1)
  [[ -s $TMP/scan.png && -e $TMP/scan-last-row ]] ||
    fail "the fake did not finish sending the scan"
  # Check both completions against the fake's last row. The HTTP client
  # and raw print sink can finish in either order after the scan ends.
  [[ ! $TMP/scan-last-row -nt $TMP/scan-returned ]] ||
    fail "NextDocument returned before the last scan row"
  [[ ! $TMP/scan-last-row -nt $OUTPUT ]] ||
    fail "the print reached the raw device before the last scan row"
  grep -q 'Waiting for the scanner\.' "$TMP/service.log" ||
    fail "the print did not wait for the scanner"
  check_hbp "$OUTPUT" 1

  # 8b. After a print failure the scanner still starts, and a fresh print
  # works once the raw link returns. Kill the 9100 fake so the native job
  # cannot connect; its three attempts fail over about 20 s.
  kill "$RAW_PID" 2>/dev/null && wait "$RAW_PID" 2>/dev/null || true
  RAW_PID=
  ipptool -q -T 120 -f "$TMP/page.pwg" -d filetype=image/pwg-raster "$URI" print-job.test ||
    fail "Print-Job with the raw link down was not accepted"
  wait_for 40 grep -q 'job not printed after 3 attempts' "$TMP/service.log" ||
    fail "native job did not report failure after the raw link went down"
  wait_for 10 spool_empty "$TMP/spool1" || fail "spool not empty after the failed native job"

  # The scanner must still work after that print failure: restart its fake
  # and run one complete eSCL job.
  kill "$SCAN_PID" 2>/dev/null && wait "$SCAN_PID" 2>/dev/null || true
  SCAN_PID=
  python3 -I "$HERE/fake54921.py" --port "$SCAN_PORT" synth --rows 30 --row-delay-ms 5 \
    >"$TMP/scan.log" 2>&1 &
  SCAN_PID=$!
  wait_for 5 grep -q '^listening ' "$TMP/scan.log" || fail "fake scanner did not restart"
  curl --noproxy '*' -fsS --max-time 30 -D "$TMP/scan2.headers" -o /dev/null \
    -H 'Content-Type: text/xml' --data-binary @"$TMP/scan.xml" \
    "http://127.0.0.1:$ESCL_PORT/eSCL/ScanJobs" || fail "scan after print failure failed"
  LOCATION2=$(awk 'tolower($1) == "location:" { sub(/\r$/, "", $2); print $2 }' "$TMP/scan2.headers")
  curl --noproxy '*' -fsS --max-time 30 -o "$TMP/scan2.png" "$LOCATION2/NextDocument" ||
    fail "NextDocument after print failure failed"
  [[ -s $TMP/scan2.png ]] || fail "scan after print failure produced no page"

  # Connectivity returns on the same raw port: a fresh native job succeeds.
  mkdir -p "$TMP/raw-out2"
  python3 -I "$HERE/fake9100.py" "$RAW_PORT" "$TMP/raw-out2" >"$TMP/raw2.log" 2>&1 &
  RAW_PID=$!
  wait_for 10 python3 -c "import socket; socket.create_connection(('127.0.0.1', $RAW_PORT)).close()" ||
    fail "fake 9100 did not come back"
  wait_for 5 test -e "$TMP/raw-out2/job-1.hbp" || fail "restarted 9100 did not record the probe"
  rm -f "$TMP/raw-out2/job-1.hbp"
  ipptool -q -T 120 -f "$TMP/page.pwg" -d filetype=image/pwg-raster "$URI" print-job.test ||
    fail "fresh Print-Job after reconnection failed"
  wait_for 20 test -e "$TMP/raw-out2/job-2.hbp" ||
    fail "fresh native job did not reach the restarted 9100"
  check_hbp "$TMP/raw-out2/job-2.hbp" 1
  wait_for 5 spool_empty "$TMP/spool1" || fail "spool not empty after the recovered native job"

  # 8c. A complete raw stream with no prompt peer close has an uncertain
  # outcome. Verify the queue exposes the warning and sends only one stream.
  kill "$RAW_PID" 2>/dev/null && wait "$RAW_PID" 2>/dev/null || true
  RAW_PID=
  python3 -I "$HERE/fake9100.py" "$RAW_PORT" "$TMP/raw-unconfirmed" 12 \
    >"$TMP/raw-unconfirmed.log" 2>&1 &
  RAW_PID=$!
  wait_for 5 grep -q '^listening ' "$TMP/raw-unconfirmed.log" ||
    fail "slow-close fake did not start"
  # Duplex on glossy also draws a resolver warning, which must not displace
  # the delivery uncertainty in the queue.
  job_test "$TMP/glossy-duplex.test" 'ATTR keyword brother-rendering native' \
    'ATTR keyword sides two-sided-long-edge' \
    'ATTR collection media-col { MEMBER keyword media-type photographic-glossy }'
  submit "$TMP/page.pwg" "$TMP/glossy-duplex.test"
  grep -q "\[Job $JOB_ID\] two-sided printing needs plain paper; printing one-sided\." \
    "$TMP/service.log" || fail "the glossy duplex job logged no resolver warning"
  grep -Fq "[Job $JOB_ID] Print head correction: from the printer." "$TMP/service.log" ||
    fail "native glossy job did not use the saved head data"
  job_status "$JOB_ID"
  [[ $MESSAGE != *two-sided* && $MESSAGE != *Changes* ]] ||
    fail "a print-option notice displaced the delivery message: $MESSAGE"
  cat >"$TMP/get-job.test" <<'TEST'
{
  OPERATION Get-Job-Attributes
  GROUP operation-attributes-tag
  ATTR charset attributes-charset utf-8
  ATTR language attributes-natural-language en
  ATTR uri printer-uri $uri
  ATTR integer job-id $job_id
  STATUS successful-ok
  EXPECT job-state WITH-VALUE 8
  EXPECT job-state-message WITH-VALUE "/delivery is unconfirmed; check the printout/"
}
TEST
  ipptool -tv -d job_id="$JOB_ID" "$URI" "$TMP/get-job.test" ||
    fail "the IPP job did not report uncertain delivery"
  wait_for 10 test -e "$TMP/raw-unconfirmed/job-1.hbp" || fail "the fake did not receive the job"
  check_hbp "$TMP/raw-unconfirmed/job-1.hbp" 1
  (( $(num_files "$TMP/raw-unconfirmed" 'job-*.hbp') == 1 )) ||
    fail "uncertain job was retried"
  wait_for 5 spool_empty "$TMP/spool1" || fail "spool not empty after uncertain delivery"
else
  echo "SKIP: print during scan requires curl"
fi

echo "PASS"
