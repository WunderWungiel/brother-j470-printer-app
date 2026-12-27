// SPDX-License-Identifier: GPL-3.0-or-later
// Whether a pass prints one way only (D FF) or either way (D 00), by the
// amount of ink on it: Brother's rule, docs/protocol/hbp.md §7.0.
#ifndef BRJ_HBP_DIRECTION_H
#define BRJ_HBP_DIRECTION_H

#include "kernel.h"

#include <stdbool.h>
#include <stdint.h>

enum { BRJ_TILE_ROWS = 13, BRJ_TILE_COLS = 128 };

typedef struct {
  unsigned cols, col_width, last_width; // tiles across, in source pixels
  bool two_sided;
  unsigned k; // rows of this pass seen so far
  // C + M + Y ink; dark: of pixels with much black.
  uint32_t total[BRJ_TILE_ROWS][BRJ_TILE_COLS], dark[BRJ_TILE_ROWS][BRJ_TILE_COLS];
} brj_direction_t;

void brj_direction_init(brj_direction_t *d, unsigned width, bool two_sided);
// Adds a row; first: it is the first the pass can print.
void brj_direction_row(brj_direction_t *d, const brj_ink_row_t *ink, bool first);
// The answer for a pass of `rows` rows, and a fresh start for the next one.
bool brj_direction_take(brj_direction_t *d, unsigned rows);

#endif
