// SPDX-License-Identifier: GPL-3.0-or-later
// Colour pipeline: plain colour uses the measured sRGB -> CMYK conversion
// (libbrj/color_calibration.h, hbp.md §7.6); HQ keeps the uncalibrated
// composite path. PAPPL lines (sRGB_8 / sGray_8 at in_dpi) become device rows of 8-bit
// ink amounts per plane, on the settings' device grid, cropped to the
// layout's imageable area.
#ifndef BRJ_COLOR_H
#define BRJ_COLOR_H

#include "hbp_settings.h"

#include <stdbool.h>
#include <stdint.h>

typedef struct brj_color_s brj_color_t;

// Called once per device row; planes[i] is s->width_px bytes of ink 0..255,
// C,M,Y,K when s->color, else K only.
typedef bool (*brj_color_emit_fn)(void *ctx, const uint8_t *const *planes);

// in_dpi must divide both device resolutions (300 or 600); in_channels is
// 1 (gray) or 3 (RGB). NULL on bad arguments or out of memory.
brj_color_t *brj_color_new(const brj_hbp_settings_t *s, unsigned in_width,
                           unsigned in_height, unsigned in_dpi,
                           unsigned in_channels);
// Feeds the next input line (in_width * in_channels bytes, top to bottom).
// Calls emit zero or more times; false if emit failed.
bool brj_color_line(brj_color_t *c, const uint8_t *line, brj_color_emit_fn emit,
                    void *ctx);
// Emits a device row still waiting for input lines that never came (they
// count as 0 ink). Does not pad the page; the writer feeds it out.
bool brj_color_flush(brj_color_t *c, brj_color_emit_fn emit, void *ctx);
void brj_color_free(brj_color_t *c);

// One sRGB pixel to C,M,Y,K ink (0..255) under s, ink scale included.
// Mono (!s->color) puts luma ink in out[3] and zeroes the rest.
void brj_color_rgb_to_cmyk(const brj_hbp_settings_t *s, uint8_t r, uint8_t g,
                           uint8_t b, uint8_t out[4]);

#endif
