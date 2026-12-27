// SPDX-License-Identifier: GPL-3.0-or-later
// One scanned page: collects its chunks (scan.md §4) compressed, then streams
// the decoded rows. Never holds a decoded frame.
#ifndef BRJ_SCAN_PAGE_H
#define BRJ_SCAN_PAGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "scan_proto.h"

typedef struct brj_scan_page_priv_s brj_scan_page_priv_t;

typedef struct brj_scan_page_s {
  unsigned number;     // from 1
  brj_scan_mode_t mode;
  int dpi;
  bool from_adf;
  unsigned width;      // delivered columns; without a layout, the A extent x2-x1
  unsigned req_height; // A extent y2-y1
  unsigned rows_sent;  // RLENGTH: row chunks; JPEG: last chunk's rows_done (<= req_height)
  unsigned height;     // delivered rows: flatbed = req_height (white-padded); ADF = rows_sent;
                       // with a layout, the layout's
  size_t row_bytes;    // colour 3*width, grey width, line-art ceil(width/8)
  const uint8_t *jpeg; // colour only: the concatenated JFIF stream (set by finish)
  size_t jpeg_len;
  bool jpeg_intact;    // colour && rows_sent == req_height == SOF height, and the layout
                       // and tone table change nothing: write jpeg as is
  brj_scan_page_priv_t *priv;
} brj_scan_page_t;

// NULL on a bad area (empty or inverted) or out of memory.
brj_scan_page_t *brj_scan_page_new(unsigned number, brj_scan_mode_t m, int dpi,
                                   const brj_scan_px_area_t *a, bool from_adf);
// The same for a page laid out by brj_scan_layout. tone (256 entries, copied)
// is applied to every grey or colour sample from the device; NULL: none.
brj_scan_page_t *brj_scan_page_new_layout(unsigned number, brj_scan_mode_t m, int dpi,
                                          const brj_scan_layout_t *l, const uint8_t *tone,
                                          bool from_adf);
// Data chunks only (JPEG for colour, ROW/RAW_ROW otherwise). false: chunk kind
// wrong for the mode, page number mismatch, more rows than req_height, JPEG
// bytes past row_bytes·req_height + 1 MiB, or out of memory. The caller
// handles PAGE_END by calling brj_scan_page_finish.
bool brj_scan_page_add(brj_scan_page_t *pg, const brj_scan_chunk_t *c);
// Sets rows_sent, height, jpeg, jpeg_len and jpeg_intact. false when the
// assembled page has no usable image data for its mode (no rows, empty rows,
// or a colour stream that is not a complete, matching JPEG).
bool brj_scan_page_finish(brj_scan_page_t *pg);
void brj_scan_page_free(brj_scan_page_t *pg);

// Streams `height` rows of `row_bytes` each, top to bottom. Pixels: 0 = black
// for colour/grey, 1 = black (MSB first) for line-art. Rows past rows_sent are
// white. false stops (fn returned false, or a decode error: err says which).
typedef bool (*brj_scan_row_fn)(void *ctx, const uint8_t *row);
bool brj_scan_page_rows(const brj_scan_page_t *pg, brj_scan_row_fn fn, void *ctx,
                        char *err, size_t errlen);

// PackBits (scan.md §4.2). Writes at most cap bytes; returns bytes produced.
size_t brj_packbits_decode(const uint8_t *src, size_t n, uint8_t *dst, size_t cap);

#endif
