// SPDX-License-Identifier: GPL-3.0-or-later
// IPP-level job request -> resolved Brother HBP settings.
//
// Requests the device can't do are downgraded to the nearest valid setting
// and explained in `warning`; only an unknown or unmeasured size fails.
#ifndef BRJ_HBP_SETTINGS_H
#define BRJ_HBP_SETTINGS_H

#include "model.h"

#include <cups/ipp.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum { BRJ_HBP_PLAIN, BRJ_HBP_HQ } brj_hbp_mode_t;
typedef enum { BRJ_DUPLEX_NONE, BRJ_DUPLEX_LONG, BRJ_DUPLEX_SHORT } brj_duplex_t;

typedef struct brj_hbp_request_s {
  const char *media, *media_type, *sides; // IPP keywords; NULL = default
  bool color;
  ipp_quality_t quality;
  bool photographic; // brother-quality=photographic
  bool ink_save;     // brother-ink-save=on
  bool borderless;   // all four media-col margins are 0
  bool printer_colors; // plain paper: imitate the printer's own rendering
                       // instead of Brother's Windows driver
} brj_hbp_request_t;

typedef struct brj_hbp_settings_s {
  brj_hbp_mode_t mode;
  bool color;      // stream carries C, M, Y (and K in plain mode); HQ is always colour
  bool grey;       // a greyscale job in a colour stream: exact two-sided pages
  bool use_k, bidir, borderless;
  bool exact;      // plain paper through libbrj/plain.c (Brother's method)
  brj_duplex_t duplex;
  const brj_media_size_t *size;
  const brj_media_type_t *type;
  const brj_hbp_layout_t *layout; // &size->hbp or &size->hbp_borderless
  uint8_t hbp_media, thickness;
  uint8_t R[2], I, P[3], US[4];
  unsigned rows_per_pass, pass_feed; // from layout table / mode
  unsigned feed_total;               // page feed total for this mode (hbp.md §7.3)
  unsigned x_dpi, y_dpi, bits, levels; // plain 600,300,4,4; HQ 1200,2400,2,3 (levels = highest)
  unsigned width_px;                 // device pixels per row (HQ = 2 * layout->width_px)
  float ink_scale;                   // 1.0; draft x0.8; ink-save x0.7
  char warning[256];                 // "" unless the request was downgraded
} brj_hbp_settings_t;

// false only when HBP can't print this at all (unknown or unmeasured size);
// err says why.
bool brj_hbp_resolve(const brj_model_t *m, const brj_hbp_request_t *rq,
                     brj_hbp_settings_t *out, char *err, size_t errlen);

#endif
