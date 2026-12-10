#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# In-container: reset the rc file, apply options, filter stdin (PS/PDF) -> stdout (HBP).
# Options:
#   lowercase key = brprintconf_mfcj470dw flag, e.g. md=Plain pt=A4 reso=Best duplex=DuplexNoTumble
#   Capitalised key = direct rc-file edit, e.g. BRResolution=300 (no brprintconf flag exists for it)
set -e
RC=/opt/brother/Printers/mfcj470dw/inf/brmfcj470dwrc
cp /opt/brother/brmfcj470dwrc.orig "$RC"
for kv in "$@"; do
  k=${kv%%=*}; v=${kv#*=}
  case "$k" in
    [a-z]*) brprintconf_mfcj470dw "-$k" "$v" >/dev/null ;;
    *) grep -q "^$k=" "$RC" || { echo "unknown rc key: $k" >&2; exit 2; }
       sed -i "s|^$k=.*|$k=$v|" "$RC" ;;
  esac
done
exec /opt/brother/Printers/mfcj470dw/lpd/filtermfcj470dw
