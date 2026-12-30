// SPDX-License-Identifier: GPL-3.0-or-later
// One input page, held in memory, seen as the printable area Brother's
// driver works on. Tests: tests/test_page.c.
#ifndef BRJ_PAGE_H
#define BRJ_PAGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct brj_page_s brj_page_t;

// channels: 1 (grey) or 3 (RGB); dpi 300 or 600. NULL on bad arguments or out
// of memory.
brj_page_t *brj_page_new(unsigned width, unsigned height, unsigned dpi,
                         unsigned channels);
void brj_page_free(brj_page_t *p);
// Holds the next line; only its stretch that isn't white takes memory.
// Missing lines are white. false: out of memory.
bool brj_page_line(brj_page_t *p, const uint8_t *line);

// Chooses the area: width x height pixels at dpi (300 or 600), its corner at
// (x, y), which may lie outside the page. 600 dpi input for a 300 dpi area is
// averaged two by two; 300 dpi input is repeated for a 600 dpi area.
void brj_page_area(brj_page_t *p, int x, int y, unsigned dpi, unsigned width,
                   unsigned height);
// Marks the page as turned from landscape, which colour enhancement must know
// (filters.h). A page is upright until then.
void brj_page_set_landscape(brj_page_t *p);
bool brj_page_landscape(const brj_page_t *p);
// Pixels [l, r) of area line y as RGB; white outside the page. rgb[0] is
// pixel l.
void brj_page_rgb(const brj_page_t *p, unsigned y, unsigned l, unsigned r,
                  uint8_t *rgb);
// Leftmost and rightmost pixel that isn't white in area lines [top, end), as
// [*l, *r). false: all white.
bool brj_page_extent(const brj_page_t *p, unsigned top, unsigned end,
                     unsigned *l, unsigned *r);

#endif
