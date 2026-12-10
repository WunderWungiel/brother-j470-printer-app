// SPDX-License-Identifier: GPL-3.0-or-later
// Synthetic scan pages for the scan_page and scan_out tests.
#ifndef BRJ_TEST_SCAN_UTIL_H
#define BRJ_TEST_SCAN_UTIL_H

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

#include <jpeglib.h>

#include "brj.h"

// A deterministic gradient JPEG, quality 95, 4:2:0 (libjpeg's default for RGB).
static inline uint8_t *make_jpeg(unsigned w, unsigned h, size_t *len) {
  struct jpeg_compress_struct ci;
  struct jpeg_error_mgr jerr;
  ci.err = jpeg_std_error(&jerr);
  jpeg_create_compress(&ci);
  unsigned char *out = NULL;
  unsigned long outlen = 0;
  jpeg_mem_dest(&ci, &out, &outlen);
  ci.image_width = w;
  ci.image_height = h;
  ci.input_components = 3;
  ci.in_color_space = JCS_RGB;
  jpeg_set_defaults(&ci);
  jpeg_set_quality(&ci, 95, TRUE);
  jpeg_start_compress(&ci, TRUE);
  uint8_t *row = malloc(3 * w);
  while (ci.next_scanline < h) {
    unsigned y = ci.next_scanline;
    for (unsigned x = 0; x < w; x++) {
      row[3 * x] = (uint8_t)(x * 255 / (w - 1));
      row[3 * x + 1] = (uint8_t)(y * 255 / (h - 1));
      row[3 * x + 2] = (uint8_t)((x + y) * 2);
    }
    JSAMPROW rp = row;
    jpeg_write_scanlines(&ci, &rp, 1);
  }
  jpeg_finish_compress(&ci);
  jpeg_destroy_compress(&ci);
  free(row);
  *len = outlen;
  return out;
}

// Feed buf to pg as 0x64 chunks of at most `slice` bytes; the last carries
// final_rows, the others a smaller count.
static inline bool feed_jpeg(brj_scan_page_t *pg, const uint8_t *buf, size_t len, size_t slice,
                             unsigned final_rows) {
  for (size_t off = 0; off < len; off += slice) {
    size_t n = len - off < slice ? len - off : slice;
    bool last = off + n == len;
    brj_scan_chunk_t c = {.kind = BRJ_CHUNK_JPEG, .id = 0x64, .page = pg->number,
                          .rows_done = last ? final_rows : 0, .payload = buf + off, .len = n};
    if (!brj_scan_page_add(pg, &c))
      return false;
  }
  return true;
}

static inline bool add_row(brj_scan_page_t *pg, bool packed, const uint8_t *p, size_t n) {
  brj_scan_chunk_t c = {.kind = packed ? BRJ_CHUNK_ROW : BRJ_CHUNK_RAW_ROW,
                        .id = packed ? 0x42 : 0x40, .page = pg->number,
                        .payload = p, .len = n};
  return brj_scan_page_add(pg, &c);
}

#endif
