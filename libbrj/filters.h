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

#endif
