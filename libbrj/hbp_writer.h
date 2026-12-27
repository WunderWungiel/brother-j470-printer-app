// SPDX-License-Identifier: GPL-3.0-or-later
// HBP stream writer: job framing, page header, pass scheduling and feeds
// (docs/protocol/hbp.md §4 and §7).
//
// Rows are streamed in top to bottom. The writer keeps only the rows that a
// pass not yet written still needs (at most one pass span) and writes each
// pass as soon as its last row has arrived.
#ifndef BRJ_HBP_WRITER_H
#define BRJ_HBP_WRITER_H

#include "hbp_settings.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Writes len bytes; false aborts the job (the writer stops and returns false).
typedef bool (*brj_write_fn)(void *ctx, const void *buf, size_t len);

bool brj_hbp_write_prologue(brj_write_fn fn, void *ctx); // NUL×4608, ESC|, ESC@
bool brj_hbp_write_epilogue(brj_write_fn fn, void *ctx); // ESC@

typedef struct brj_hbp_writer_s brj_hbp_writer_t;

// s must outlive the writer. NULL on allocation failure or invalid settings.
brj_hbp_writer_t *brj_hbp_writer_new(const brj_hbp_settings_t *s,
                                     brj_write_fn fn, void *ctx);

// side: 0 simplex, 1 front, 2 back. rotated: the page is emitted turned
// 180° (top/bottom S swapped); the caller has already turned the pixels.
bool brj_hbp_writer_page_begin(brj_hbp_writer_t *w, int side, bool rotated);

// One device row (s->y_dpi), top to bottom from the layout's first
// printable line. planes[i] holds packed pixels (s->bits per pixel, MSB
// first, s->width_px pixels); planes is C,M,Y,K (colour) or K only (mono).
// planes == NULL or planes[i] == NULL means blank. Rows past the last line
// the layout can print are dropped.
bool brj_hbp_writer_row(brj_hbp_writer_t *w, const uint8_t *const *planes);

// The nozzle (0..209) that will print the next row, if that row has ink.
unsigned brj_hbp_writer_next_nozzle(brj_hbp_writer_t *w);

// Flushes the remaining passes, feeds the page out (hbp.md §7.3), writes FF.
bool brj_hbp_writer_page_end(brj_hbp_writer_t *w);

// Input rows currently held for passes not yet written (for tests).
size_t brj_hbp_writer_buffered_rows(const brj_hbp_writer_t *w);

void brj_hbp_writer_free(brj_hbp_writer_t *w);

#endif
