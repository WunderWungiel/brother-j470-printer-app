// SPDX-License-Identifier: GPL-3.0-or-later
// What Brother's Windows driver does to a whole page before it becomes ink.
// Tests: tests/test_filters.c.
#ifndef BRJ_FILTERS_H
#define BRJ_FILTERS_H

#include "page.h"

// Ink-save: solid areas fade, lines and edges stay. Works on the area of
// `in`, which must be width x height pixels at dpi. Returns a new page of
// that size, or NULL: out of memory.
brj_page_t *brj_filter_ink_save(const brj_page_t *in, unsigned dpi,
                                unsigned width, unsigned height);

// Brother's colour enhancement. All values can be zero: the page still gets
// its levels stretched and its colours a little stronger.
typedef struct {
  int brightness, contrast, red, green, blue;
  int density, white_balance; // -2 .. 2
} brj_enhance_t;

// Levels and colour strength. Like brj_filter_ink_save; band: lines per band
// (hbp.md §7.0), of which only the first pixel counts for the levels, as in
// Brother's driver; grey: the page prints in black only; landscape: the page
// was turned, and the driver's first pixel is now in the band's last line.
brj_page_t *brj_filter_enhance(const brj_page_t *in, unsigned dpi, unsigned width,
                               unsigned height, unsigned band, const brj_enhance_t *e,
                               bool grey, bool landscape);

// The filters the settings ask for, on the page's area. *out: the changed page,
// for the caller to free, or NULL if there is nothing to do. false: out of
// memory.
struct brj_hbp_settings_s;
bool brj_filter_page(const struct brj_hbp_settings_s *s, const brj_page_t *in,
                     brj_page_t **out);

#endif
