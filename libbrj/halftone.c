// SPDX-License-Identifier: GPL-3.0-or-later
// Serpentine Floyd-Steinberg to N levels; pixel fields per hbp.md §4.3.
// Tests: tests/test_halftone.c.
//
// Values are kept in integer units of ink*16*levels, so level q is exactly
// q*255*16 and error splits into sixteenths without drift.
#include "halftone.h"

#include <stdlib.h>
#include <string.h>

struct brj_halftone_s {
  unsigned width, levels, bits;
  unsigned long row; // rows done; even rows go left to right
  int32_t *cur, *next; // width + 2 each; index x + 1 (guard cells at both ends)
};

brj_halftone_t *brj_halftone_new(unsigned width, unsigned levels,
                                 unsigned bits) {
  if (width == 0 || levels == 0 || (bits != 2 && bits != 4) ||
      levels > (1u << bits) - 1)
    return NULL;
  brj_halftone_t *h = calloc(1, sizeof *h);
  if (!h)
    return NULL;
  h->width = width, h->levels = levels, h->bits = bits;
  h->cur = calloc((size_t)width + 2, sizeof *h->cur);
  h->next = calloc((size_t)width + 2, sizeof *h->next);
  if (!h->cur || !h->next) {
    brj_halftone_free(h);
    return NULL;
  }
  return h;
}

void brj_halftone_free(brj_halftone_t *h) {
  if (!h)
    return;
  free(h->cur);
  free(h->next);
  free(h);
}

bool brj_halftone_row(brj_halftone_t *h, const uint8_t *in, uint8_t *out) {
  const int32_t step = 255 * 16;                       // one level
  const int32_t lim = 255 * 16 * (int32_t)h->levels;   // error clamp: ±255 ink
  const unsigned ppb = 8 / h->bits;
  size_t nbytes = ((size_t)h->width * h->bits + 7) / 8;
  memset(out, 0, nbytes);
  memset(h->next, 0, ((size_t)h->width + 2) * sizeof *h->next);

  bool ltr = (h->row & 1) == 0, any = false;
  int dir = ltr ? 1 : -1;
  for (unsigned n = 0; n < h->width; n++) {
    unsigned x = ltr ? n : h->width - 1 - n;
    int32_t *e = &h->cur[x + 1];
    if (in[x] == 0) {
      // Paper white stays white; its pending error is dropped. A deliberate
      // departure from plain Floyd-Steinberg: without it, error carried in
      // from an inked edge scatters stray dots over white paper.
      continue;
    }
    int32_t err = *e;
    if (err > lim)
      err = lim;
    else if (err < -lim)
      err = -lim;
    int32_t v = (int32_t)in[x] * 16 * (int32_t)h->levels + err;
    int32_t q = v <= 0 ? 0 : (v + step / 2) / step;
    if (q > (int32_t)h->levels)
      q = (int32_t)h->levels;
    int32_t d = v - q * step;
    int32_t a = d * 7 / 16, b = d * 3 / 16, c = d * 5 / 16;
    h->cur[x + 1 + dir] += a;
    h->next[x + 1 - dir] += b;
    h->next[x + 1] += c;
    h->next[x + 1 + dir] += d - a - b - c;
    if (q) {
      any = true;
      out[x / ppb] |= (uint8_t)(q << (8 - h->bits * (x % ppb + 1)));
    }
  }

  int32_t *t = h->cur;
  h->cur = h->next;
  h->next = t;
  h->cur[0] = h->cur[h->width + 1] = 0; // error pushed off the edges is lost
  h->row++;
  return any;
}
