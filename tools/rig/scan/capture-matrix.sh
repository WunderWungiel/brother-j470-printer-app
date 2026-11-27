#!/usr/bin/env bash
# Run the flatbed scan matrix (or a named subset) through capture.sh.
#   capture-matrix.sh            # all flatbed cases
#   capture-matrix.sh adf        # ADF: owner loads 3 pages first
#   capture-matrix.sh adf-empty  # ADF with nothing loaded (error case)
# Output: fixtures/private/scan/<case>.{pcap,pnm,log}  (gitignored)
set -uo pipefail
here=$(cd "$(dirname "$0")" && pwd)
cap="$here/capture.sh"
set_=${1:-flatbed}
run() { echo "== $1"; "$cap" "$@" || echo "   (rc=$?)"; }
declare -A MODE=([colour]='24bit Color[Fast]' [grey]='True Gray' [lineart]='Black & White')
case "$set_" in
  flatbed)
    for m in colour grey lineart; do
      for r in 100 300 600; do
        run "fb-$m-$r" --source FlatBed --mode "${MODE[$m]}" --resolution "$r"
        run "fb-$m-$r-sub" --source FlatBed --mode "${MODE[$m]}" --resolution "$r" \
            -l 20 -t 20 -x 50 -y 50
      done
    done ;;
  adf)
    run adf-colour-300 --source 'Automatic Document Feeder(left aligned)' \
        --mode "${MODE[colour]}" --resolution 300 --batch="/out/adf-colour-300-p%d.pnm" ;;
  adf-empty)
    run adf-empty --source 'Automatic Document Feeder(left aligned)' \
        --mode "${MODE[colour]}" --resolution 300 ;;
  *) echo "unknown set: $set_" >&2; exit 2 ;;
esac
