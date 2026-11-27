#!/usr/bin/env bash
# Service smoke test: brother-j470 in front of an ippeveprinter fake.
# Usage: service-smoke.sh <brother-j470 binary> <mkpwg binary>
set -euo pipefail

SERVICE=${1:?usage: service-smoke.sh brother-j470 mkpwg}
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
SVC_PID=
cleanup() {
  [[ -n $SVC_PID ]] && kill "$SVC_PID" 2>/dev/null && wait "$SVC_PID" 2>/dev/null
  [[ -n $FAKE_PID ]] && kill "$FAKE_PID" 2>/dev/null && wait "$FAKE_PID" 2>/dev/null
  rm -rf "$TMP"
}
trap cleanup EXIT

fail() {
  echo "FAIL: $*"
  echo "--- service log"; cat "$TMP/service.log" 2>/dev/null || true
  echo "--- fake log"; tail -n 40 "$TMP/fake.log" 2>/dev/null || true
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

# 2. Service.
PORT=$(free_port)
mkdir -p "$TMP/state" "$TMP/spool/passthru"
# Left behind by a killed service; startup must remove it.
touch "$TMP/spool/passthru/brj-job-stale"
BRJ_DEVICE_HOST=127.0.0.1 BRJ_DEVICE_IPP_PORT=$FAKE_PORT BRJ_LISTEN_PORT=$PORT \
  BRJ_STATE_DIR="$TMP/state" BRJ_SPOOL_DIR="$TMP/spool" \
  "$SERVICE" server -o log-level=debug -o log-file="$TMP/service.log" &
SVC_PID=$!
URI="ipp://localhost:$PORT/ipp/print"
wait_for 15 ipptool -q "$URI" get-printer-attributes.test ||
  fail "service did not answer Get-Printer-Attributes within 15 s"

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

# The device is borderless for only some sizes and PAPPL cannot say which,
# so no size may be offered with 0 margins.
if grep -E 'media-(left|right|top|bottom)-margin-supported' <<<"$ATTRS" |
   grep -Eq '= (0,|.*,0(,|$)|0$)'; then
  fail "a 0 (borderless) margin is advertised"
fi
[[ -s $TMP/state/state.conf ]] || fail "state.conf was not written on first start"
[[ ! -e $TMP/spool/passthru/brj-job-stale ]] || fail "stale spool file was not removed"

# 4. Print through to the fake.
"$MKPWG" "$TMP/page.pwg"
ipptool -q -f "$TMP/page.pwg" -d filetype=image/pwg-raster "$URI" print-job.test ||
  fail "Print-Job to the service failed"
num_output() { local f=("$TMP"/fake-out/*); [[ -e ${f[0]} ]] && echo ${#f[@]} || echo 0; }
has_outputs() { (($(num_output) >= $1)); }
wait_for 20 has_outputs 1 || fail "no document reached the fake device within 20 s"

# 5. PAPPL does not repeat PWG raster pages per copy, so copies must reach
# the device.
"$MKPWG" "$TMP/two.pwg" 2
sed 's/ATTR integer copies 1/ATTR integer copies 2/' \
  "$(dirname "$(command -v ipptool)")/../share/cups/ipptool/print-job.test" >"$TMP/copies2.test"
ipptool -q -f "$TMP/two.pwg" -d filetype=image/pwg-raster "$URI" "$TMP/copies2.test" ||
  fail "Print-Job copies=2 to the service failed"
wait_for 20 has_outputs 2 || fail "copies=2 job did not reach the fake device within 20 s"
grep -q '^ *copies (integer) 2$' "$TMP/fake.log" ||
  fail "copies=2 was not passed to the device"

# 6. Our pass-through spool must be empty once the job has been handed on.
passthru_empty() { [[ -z $(ls -A "$TMP/spool/passthru" 2>/dev/null) ]]; }
wait_for 5 passthru_empty || fail "pass-through spool not empty: $(ls -A "$TMP/spool/passthru")"

# 7. The real device's mDNS name (warning only).
if ! getent hosts BRW2C337A54A224.local >/dev/null; then
  echo "WARN: mDNS hostname not resolvable — install/enable nss-mdns"
fi

echo "PASS"
