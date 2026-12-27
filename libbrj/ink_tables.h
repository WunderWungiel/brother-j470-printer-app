// SPDX-License-Identifier: GPL-3.0-or-later
// Colour, dot and noise tables of Brother's Windows driver. Data:
// ink_tables.c.
#ifndef BRJ_INK_TABLES_H
#define BRJ_INK_TABLES_H

#include <stdint.h>

// Dot sizes 1..4 of one ink; modes with three sizes leave the last unused.
typedef struct {
  int16_t th[4];  // smallest running value each size prints at, before noise
  int16_t sub[4]; // ink each size takes off it
  int16_t blank;  // taken off where a pixel has no ink
} brj_level_t;

typedef struct {
  // RGB lattice, index (r*17 + g)*17 + b, to C, M, Y, K in 0..1023.
  const uint16_t (*grid)[4];
  // Ink curves of 256 entries, 0..65535. mono is indexed by 255 - grey.
  const uint16_t *cmy, *k, *mono;
  uint16_t limit; // most ink in all, 0..4092
  uint8_t noise_shift;
  brj_level_t level[4]; // K, C, M, Y
} brj_ink_set_t;

// Last index: natural, vivid, or no colour matching, which greys mixed from
// several inks use too.
// Plain paper: [draft, normal, photographic][one-sided, envelope, two-sided,
// two-sided mode 2].
extern const brj_ink_set_t brj_ink_plain[3][4][3];
// Other paper: [inkjet, glossy, high gloss, transparency][small, fine, best].
// No grid: the driver has no such mode there.
extern const brj_ink_set_t brj_ink_special[4][3][3];

extern const uint8_t brj_dither_tile[128 * 128];
extern const brj_level_t brj_dither_levels[2][4]; // Draft, Normal by KCMY
extern const int16_t brj_ink_noise[65536]; // 256 x 256 threshold noise
extern const int16_t brj_ink_seed[256];    // cyan's starting error, repeated
extern const int16_t brj_pass_noise[1024]; // spreads Best's dots over passes
// Index (b*17 + g)*17 + r of the position inside a lattice cell: bit k set
// when Brother's weight for corner k is one below the formula's.
extern const uint8_t brj_ink_weight_fix[4913];

// Ink-save (filters.c).
extern const uint8_t brj_ink_save_tone[256], brj_ink_save_light[256];
extern const float brj_ink_save_part[256];

#endif
