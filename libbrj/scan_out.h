// SPDX-License-Identifier: GPL-3.0-or-later
// Writes one scanned page to a PNM, PNG or JPEG file, atomically.
#ifndef BRJ_SCAN_OUT_H
#define BRJ_SCAN_OUT_H

#include <stdbool.h>
#include <stddef.h>

#include "scan_page.h"

typedef enum { BRJ_OUT_PNM, BRJ_OUT_PNG, BRJ_OUT_JPEG } brj_out_format_t;

// By extension, case-insensitive: .pnm .ppm .pgm .pbm / .png / .jpg .jpeg.
// false if none.
bool brj_out_format_from_path(const char *path, brj_out_format_t *out);

// Writes <path>.part, then renames it to path. On false (err set) no file is
// left at either name.
//   PNM:  P6 colour, P5 grey (maxval 255), P4 line-art.
//   PNG:  RGB8, Gray8, Gray1 (line-art bits inverted: PNG uses 0 = black);
//         pHYs from dpi.
//   JPEG: colour with jpeg_intact is the device's stream as is; otherwise
//         re-encoded at quality 90 (grey as one component). Line-art fails.
bool brj_scan_page_write(const brj_scan_page_t *pg, brj_out_format_t f, const char *path,
                         char *err, size_t errlen);

#endif
