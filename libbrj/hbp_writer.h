// SPDX-License-Identifier: GPL-3.0-or-later
// HBP stream writer: page header, band markers and, through hbp_passes.h,
// the passes (docs/protocol/hbp.md §4 and §7). Byte for byte what Brother's
// Windows driver writes, but without the login name it puts in every header.
#ifndef BRJ_HBP_WRITER_H
#define BRJ_HBP_WRITER_H

#include "hbp_settings.h"
#include "kernel.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// NUL×4608, ESC|, ESC@. jpeg: the ESC| of JPEG jobs (hbp_jpeg.h).
bool brj_hbp_write_prologue(brj_write_fn fn, void *ctx, bool jpeg);
bool brj_hbp_write_epilogue(brj_write_fn fn, void *ctx); // ESC@

typedef struct brj_hbp_writer_s brj_hbp_writer_t;

// s must outlive the writer. NULL on allocation failure or invalid settings.
brj_hbp_writer_t *brj_hbp_writer_new(const brj_hbp_settings_t *s,
                                     brj_write_fn fn, void *ctx);

// side: 0 simplex, 1 front, 2 back. turned: the caller has turned the page's
// pixels by 180 degrees; the margins in the header follow.
bool brj_hbp_writer_page_begin(brj_hbp_writer_t *w, int side, bool turned);
// One data row (s->y_dpi, s->row_bytes per plane), top to bottom from the
// printable area's first line. planes and ink as in kernel.h; planes may be
// NULL. Rows past the area are dropped, missing ones are blank.
bool brj_hbp_writer_row(brj_hbp_writer_t *w, const uint8_t *const *planes,
                        const brj_ink_row_t *ink);
// The nozzle (0..209) that will print the next row.
unsigned brj_hbp_writer_next_nozzle(const brj_hbp_writer_t *w);

typedef struct {
  size_t len;     // bytes written for the page
  size_t release; // where Windows puts `t` when another page follows
} brj_hbp_page_info_t;

// Flushes the remaining passes and feeds the page out. The form feed is the
// caller's: whether there is one depends on what follows. info may be NULL.
bool brj_hbp_writer_page_end(brj_hbp_writer_t *w, brj_hbp_page_info_t *info);

void brj_hbp_writer_free(brj_hbp_writer_t *w);

#endif
