#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Run the flatbed scan matrix (or a named subset) through capture.sh.
#   capture-matrix.sh            # all flatbed cases
#   capture-matrix.sh adf        # ADF: owner loads 3 pages first
#   capture-matrix.sh adf-empty  # ADF with nothing loaded (error case)
# Phase 3 gap sets (owner action in brackets):
#   res            more native resolutions, sub-area   [page on glass]
#   errdif         Gray[Error Diffusion], sub-area      [page on glass]
#   adf-rle        grey + line-art ADF batches          [2 pages in feeder before EACH case]
#   fb-adf-loaded  FlatBed asked, feeder loaded         [1 page in feeder]
#   cancel         SIGINT mid-scan, then a scan at once [page on glass]
#   busy           second scan while the first runs    [page on glass]
# Output: fixtures/private/scan/<case>.{pcap,pnm,log}  (gitignored)
set -uo pipefail
here=$(cd "$(dirname "$0")" && pwd)
cap="$here/capture.sh"
set_=${1:-flatbed}
run() { echo "== $1"; "$cap" "$@" || echo "   (rc=$?)"; }
declare -A MODE=([colour]='24bit Color[Fast]' [grey]='True Gray' [lineart]='Black & White'
                 [errdif]='Gray[Error Diffusion]')
ADF='Automatic Document Feeder(left aligned)'
SUB=(-l 20 -t 20 -x 50 -y 50)
pause() { read -r -p "   $1 — press Enter when ready " _; }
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
  res)
    for r in 150 200 400 1200; do
      run "fb-colour-$r-sub" --source FlatBed --mode "${MODE[colour]}" --resolution "$r" "${SUB[@]}"
    done
    run fb-grey-1200-sub --source FlatBed --mode "${MODE[grey]}" --resolution 1200 "${SUB[@]}"
    run fb-lineart-1200-sub --source FlatBed --mode "${MODE[lineart]}" --resolution 1200 "${SUB[@]}" ;;
  errdif)
    run fb-errdif-300-sub --source FlatBed --mode "${MODE[errdif]}" --resolution 300 "${SUB[@]}" ;;
  adf-rle)
    for m in grey lineart; do
      pause "load 2 pages in the feeder for adf-$m-300"
      run "adf-$m-300" --source "$ADF" --mode "${MODE[$m]}" --resolution 300 \
          --batch="/out/adf-$m-300-p%d.pnm"
    done ;;
  fb-adf-loaded)
    run fb-adf-loaded --source FlatBed --mode "${MODE[colour]}" --resolution 300 "${SUB[@]}" ;;
  cancel)
    echo "== cancel-fb-600 (SIGINT after 25 s, mid-data)"
    "$cap" --interrupt-after 25 cancel-fb-600 --source FlatBed --mode "${MODE[colour]}" \
        --resolution 600 || echo "   (rc=$?)"
    run after-cancel --source FlatBed --mode "${MODE[colour]}" --resolution 100 "${SUB[@]}" ;;
  busy)
    echo "== busy-a (background)"
    "$cap" busy-a --source FlatBed --mode "${MODE[colour]}" --resolution 600 &
    apid=$!
    sleep 1
    run busy-b --source FlatBed --mode "${MODE[colour]}" --resolution 100 "${SUB[@]}"
    wait $apid || echo "   (busy-a rc=$?)" ;;
  *) echo "unknown set: $set_" >&2; exit 2 ;;
esac
