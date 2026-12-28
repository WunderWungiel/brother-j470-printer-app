// SPDX-License-Identifier: GPL-3.0-or-later
// Raster helpers: in-place page transforms on a packed, chunky page buffer.
#ifndef BRJ_RASTER_UTIL_H
#define BRJ_RASTER_UTIL_H

#include <cups/raster.h>
#include <stdbool.h>

// Rotates a packed page (width*height pixels, bytes_per_pixel each, rows
// with no padding) by 180 degrees in place: pixel order is reversed.
void brj_rotate_page_180(unsigned char *page, unsigned width, unsigned height,
                         unsigned bytes_per_pixel);

// Header for the same page at half the resolution: HWResolution / 2,
// width and height rounded up. false unless the header is 8 bits per
// colour, chunky, with whole-byte pixels and an even resolution.
bool brj_halve_header(const cups_page_header2_t *in, cups_page_header2_t *out);

// One half-resolution line from two full-resolution lines a and b (each
// width pixels of bytes_per_pixel 8-bit samples): every 2x2 block is
// averaged (rounded), an odd last column with itself. out holds
// (width + 1) / 2 pixels.
void brj_halve_line(const unsigned char *a, const unsigned char *b,
                    unsigned width, unsigned bytes_per_pixel,
                    unsigned char *out);

// Width and height from the start of a PNG or JPEG file. false: neither, or
// damaged.
bool brj_picture_size(const char *path, unsigned *width, unsigned *height);

#endif
