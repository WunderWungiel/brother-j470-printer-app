#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Build `brj` with another plain-colour table, leaving the source tree alone.
# usage: build-candidate.sh <table.h> <output-brj>
set -eu
[ $# -eq 2 ] || { sed -n '3,4s/^# //p' "$0" >&2; exit 2; }
root=$(cd "$(dirname "$0")/../../.." && pwd)
table=$(realpath "$1")
# The table has the same include guard as color_calibration.h, so including it
# first replaces the committed one.
grep -q '^#define BRJ_COLOR_CALIBRATION_H' "$table"
flags=$(pkg-config --cflags --libs cups libjpeg libpng libxml-2.0)
# shellcheck disable=SC2086
"${CC:-cc}" -std=c17 -O2 -Wno-unused-const-variable -include "$table" -I"$root/libbrj" \
  -o "$2" "$root/src/brj.c" "$root"/libbrj/*.c $flags -lm -lpthread
