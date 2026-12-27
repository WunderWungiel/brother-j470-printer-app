// SPDX-License-Identifier: GPL-3.0-or-later
// What a halftoning kernel hands on: data rows, top to bottom.
#ifndef BRJ_KERNEL_H
#define BRJ_KERNEL_H

#include <stdbool.h>
#include <stdint.h>

// The ink of a row whose dots were placed, 0..1023, before any correction
// for the print head. [l, r) is the part of the row that was looked at.
typedef struct {
  const int16_t *cmyk; // 4 per source pixel, from pixel 0 on
  unsigned l, r;
  bool backwards;      // dots placed from right to left
} brj_ink_row_t;

typedef struct {
  // planes: packed dots of C, M, Y, K, or of K alone; NULL when empty. ink is
  // NULL for the rows of a white band.
  bool (*row)(void *ctx, const uint8_t *const *planes, const brj_ink_row_t *ink);
  // The nozzle (0..209) that will print the next row.
  unsigned (*nozzle)(void *ctx);
  void *ctx;
} brj_kernel_out_t;

#endif
