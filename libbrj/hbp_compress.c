// HBP row compression: a zero run (up to 31) then a literal run (up to 7),
// per control byte. Any valid encoding decodes the same; this one folds a
// lone zero into the literal run (cheaper than a new control byte) and
// stops at the last non-zero byte.
#include "hbp_compress.h"

#include <string.h>

#define ZERO_MAX 31
#define LIT_MAX 7

size_t brj_hbp_compress_bound(size_t n) { return n + n / 7 + 2; }

size_t brj_hbp_compress_row(const uint8_t *row, size_t n, uint8_t *out) {
  size_t end = n;
  while (end > 0 && row[end - 1] == 0)
    end--;

  size_t i = 0, o = 0;
  while (i < end) {
    unsigned z = 0;
    while (i < end && row[i] == 0 && z < ZERO_MAX) {
      i++;
      z++;
    }
    // Literals up to the next run of >= 2 zeros. row[end - 1] is non-zero,
    // so a zero at i always has a byte after it.
    size_t start = i;
    unsigned l = 0;
    while (i < end && l < LIT_MAX && !(row[i] == 0 && row[i + 1] == 0)) {
      i++;
      l++;
    }
    out[o++] = (uint8_t)((l << 5) | z);
    memcpy(out + o, row + start, l);
    o += l;
  }
  return o;
}
