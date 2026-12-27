// SPDX-License-Identifier: GPL-3.0-or-later
#include "hbp_direction.h"

#include <string.h>

void brj_direction_init(brj_direction_t *d, unsigned width, bool two_sided) {
  memset(d, 0, sizeof *d);
  d->cols = width < 49 ? 1 : width / 49;
  if (d->cols > BRJ_TILE_COLS)
    d->cols = BRJ_TILE_COLS;
  d->col_width = width / d->cols;
  d->last_width = d->col_width + width % d->col_width;
  d->two_sided = two_sided;
}

void brj_direction_row(brj_direction_t *d, const brj_ink_row_t *ink, bool first) {
  if (first)
    d->k = 0;
  for (unsigned n = 0; n < ink->r - ink->l; n++) {
    unsigned x = ink->backwards ? ink->r - 1 - n : ink->l + n;
    unsigned row = d->k / 16, col = x / d->col_width;
    if (n == 0)
      d->k++; // Brother counts the row here, so its first pixel is behind
    const int16_t *v = ink->cmyk + 4 * (size_t)x;
    int sum = v[0] + v[1] + v[2];
    if (!sum || row >= BRJ_TILE_ROWS || col >= d->cols)
      continue;
    d->total[row][col] += (uint32_t)sum;
    if (v[3] >= 56)
      d->dark[row][col] += (uint32_t)sum;
  }
}

bool brj_direction_take(brj_direction_t *d, unsigned rows) {
  // [two-sided][total or dark, first and last tile row; the same, between]
  static const double limits[2][4] = {
      {0.168298317, 0.042399576, 0.175298247, 0.053399466},
      {0.15868413, 0.15278472, 0.10988901, 0.10988901}};
  const double *lim = limits[d->two_sided];
  unsigned tiles = rows < 16 ? 1 : rows / 16;
  unsigned last = rows == 209 ? 17 : rows < 16 ? rows : rows - 16 * (tiles - 1);
  bool one_way = false;
  for (unsigned c = 0; c < d->cols && !one_way; c++)
    for (unsigned t = 0; t < tiles && t < BRJ_TILE_ROWS && !one_way; t++) {
      unsigned h = t == tiles - 1 ? last : 16;
      unsigned w = c == d->cols - 1 ? d->last_width : d->col_width;
      double full = (double)(int)(h * w * 3069);
      const double *l = lim + (t == 0 || t == BRJ_TILE_ROWS - 1 ? 0 : 2);
      one_way = (double)d->total[t][c] / full > l[0] ||
                (double)d->dark[t][c] / full > l[1];
    }
  d->k = 0;
  memset(d->total, 0, sizeof d->total);
  memset(d->dark, 0, sizeof d->dark);
  return one_way;
}
