// SPDX-License-Identifier: GPL-3.0-or-later
// HBP row compression: a zero run (up to 31) then a literal run (up to 7),
// per control byte. The encoding is Brother's exactly (hbp.md §4.3); it
// re-encodes every captured row byte for byte (test_hbp_compress):
//   - zero runs take 0x1F per 31 zeros; the rest (0..30) goes in the
//     control byte of the literals after it, so a zero field of 31 never
//     carries literals;
//   - literals are non-zero bytes only;
//   - the row is written out to its full width, trailing zeros included.
//     The device does not pad a short row: it reads the missing tail from
//     the bytes that follow (docs/acceptance/printing.md, Step 2).
#include "hbp_compress.h"

#include <string.h>

#define ZERO_MAX 31
#define LIT_MAX 7

size_t brj_hbp_compress_bound(size_t n) { return n + n / 7 + 2; }

size_t brj_hbp_compress_row(const uint8_t *row, size_t n, uint8_t *out) {
  size_t i = 0, o = 0;
  while (i < n && row[i] == 0)
    i++;
  if (i == n)
    return 0; // all zero: the caller emits 'Z'

  i = 0;
  while (i < n) {
    unsigned z = 0;
    while (i < n && row[i] == 0) {
      i++;
      if (++z == ZERO_MAX && (i == n || row[i] == 0)) {
        out[o++] = ZERO_MAX; // a full run with more zeros (or the end) after it
        z = 0;
      }
    }
    if (i == n) {
      if (z)
        out[o++] = (uint8_t)z;
      break;
    }
    if (z == ZERO_MAX) { // exactly 31 before literals: 0x1F, then a 0 field
      out[o++] = ZERO_MAX;
      z = 0;
    }
    size_t start = i;
    while (i < n && row[i] != 0 && i - start < LIT_MAX)
      i++;
    out[o++] = (uint8_t)(((i - start) << 5) | z);
    memcpy(out + o, row + start, i - start);
    o += i - start;
  }
  return o;
}
