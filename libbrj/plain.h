// SPDX-License-Identifier: GPL-3.0-or-later
// Plain paper with the colour, ink curves and dot method of Brother's Windows
// driver (docs/protocol/hbp.md §7.7, which also lists what still differs). Without head data the
// dots of one-sided sheets equal those of Brother's Linux filter.
#ifndef BRJ_PLAIN_H
#define BRJ_PLAIN_H

#include "hbp_settings.h"
#include "head.h"

#include <stdbool.h>
#include <stdint.h>

typedef struct brj_plain_s brj_plain_t;

// One device row, packed 4 bits per pixel; planes[i] is NULL when empty.
// C, M, Y, K when s->color, else K only.
typedef bool (*brj_plain_emit_fn)(void *ctx, const uint8_t *const *planes);
// The nozzle (0..209) that will print the next emitted row.
typedef unsigned (*brj_plain_nozzle_fn)(void *ctx);

// s must be plain mode. in_dpi 300 or 600; in_channels 1 (gray) or 3 (RGB).
// head NULL: no head correction. rotate: turn the page by 180 degrees.
// NULL on bad arguments or out of memory. s and head are copied.
brj_plain_t *brj_plain_new(const brj_hbp_settings_t *s, unsigned in_width,
                           unsigned in_height, unsigned in_dpi,
                           unsigned in_channels, const brj_head_t *head,
                           bool rotate);
// Holds the next input line; only its inked stretch takes memory. The dots
// depend on the whole page's left and right ink edges, so nothing is emitted
// before the page is complete.
bool brj_plain_line(brj_plain_t *p, const uint8_t *line);
// Emits every device row of the imageable area, top to bottom. nozzle may be
// NULL without head data.
bool brj_plain_finish(brj_plain_t *p, brj_plain_emit_fn emit,
                      brj_plain_nozzle_fn nozzle, void *ctx);
void brj_plain_free(brj_plain_t *p);

// One colour to C, M, Y, K ink, 0..1023, after the ink curves and total limit.
void brj_plain_rgb_to_cmyk(uint8_t r, uint8_t g, uint8_t b, int16_t out[4]);

#endif
