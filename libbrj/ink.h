// SPDX-License-Identifier: GPL-3.0-or-later
// Pixels to amounts of ink with the tables of Brother's Windows driver
// (docs/protocol/hbp.md §7.7).
#ifndef BRJ_INK_H
#define BRJ_INK_H

#include "hbp_settings.h"
#include "ink_tables.h"

#include <stdbool.h>
#include <stdint.h>

typedef struct {
  const brj_ink_set_t *set;
  uint16_t cmy[1024], k[1024]; // the set's curves, 0..1023
  int16_t mono[256];
} brj_ink_t;

// NULL: the driver's tables for these settings are not built in.
const brj_ink_set_t *brj_ink_set_for(const brj_hbp_settings_t *s);
void brj_ink_init(brj_ink_t *ink, const brj_ink_set_t *set);

typedef enum {
  BRJ_INK_COLOR,
  BRJ_INK_GREY, // greys mixed from the inks a colour page has
  BRJ_INK_BLACK // black alone
} brj_ink_use_t;

// n RGB pixels to C, M, Y, K ink, 0..1023, after the curves and total limit.
void brj_ink_line(const brj_ink_t *ink, brj_ink_use_t use, const uint8_t *rgb,
                  unsigned n, int16_t (*out)[4]);

#endif
