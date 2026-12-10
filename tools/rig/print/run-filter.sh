#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# run-filter.sh <input.ps|pdf> <out.hbp> [KEY=VALUE ...]
# Runs Brother's lpd filter offline (--network none) in brj-rig-print. See entry.sh for KEY syntax.
set -euo pipefail
[[ $# -ge 2 ]] || { echo "usage: $0 <input.ps> <out.hbp> [KEY=VALUE ...]" >&2; exit 2; }
in=$1 out=$2; shift 2
mkdir -p "$(dirname "$out")"
docker run --rm -i --network none --platform linux/386 brj-rig-print "$@" < "$in" > "$out.part"
mv -f "$out.part" "$out"
