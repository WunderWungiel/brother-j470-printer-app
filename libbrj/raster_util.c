// SPDX-License-Identifier: GPL-3.0-or-later
#include "raster_util.h"

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

void brj_rotate_page_180(unsigned char *page, unsigned width, unsigned height,
                         unsigned bytes_per_pixel) {
  // A 180-degree rotation of a packed page is a reversal of pixel order.
  size_t n = (size_t)width * height;
  if (!page || n < 2 || bytes_per_pixel == 0)
    return;
  unsigned char *a = page;
  unsigned char *b = page + (n - 1) * bytes_per_pixel;
  while (a < b) {
    for (unsigned k = 0; k < bytes_per_pixel; k++) {
      unsigned char t = a[k];
      a[k] = b[k];
      b[k] = t;
    }
    a += bytes_per_pixel;
    b -= bytes_per_pixel;
  }
}

bool brj_halve_header(const cups_page_header2_t *in, cups_page_header2_t *out) {
  if (!in || !out || in->cupsBitsPerColor != 8 ||
      in->cupsColorOrder != CUPS_ORDER_CHUNKED ||
      in->cupsBitsPerPixel % 8 != 0 || in->cupsBitsPerPixel == 0 ||
      in->cupsBytesPerLine != in->cupsWidth * (in->cupsBitsPerPixel / 8) ||
      in->HWResolution[0] % 2 || in->HWResolution[1] % 2 ||
      in->HWResolution[0] == 0 || in->HWResolution[1] == 0)
    return false;
  *out = *in;
  out->HWResolution[0] = in->HWResolution[0] / 2;
  out->HWResolution[1] = in->HWResolution[1] / 2;
  out->cupsWidth = (in->cupsWidth + 1) / 2;
  out->cupsHeight = (in->cupsHeight + 1) / 2;
  out->cupsBytesPerLine = out->cupsWidth * (in->cupsBitsPerPixel / 8);
  return true;
}

void brj_halve_line(const unsigned char *a, const unsigned char *b,
                    unsigned width, unsigned bytes_per_pixel,
                    unsigned char *out) {
  unsigned bpp = bytes_per_pixel;
  for (unsigned x = 0; x < width; x += 2) {
    unsigned x1 = x + 1 < width ? x + 1 : x;
    for (unsigned k = 0; k < bpp; k++) {
      unsigned sum = a[x * bpp + k] + a[x1 * bpp + k] + b[x * bpp + k] +
                     b[x1 * bpp + k];
      out[(x / 2) * bpp + k] = (unsigned char)((sum + 2) / 4);
    }
  }
}

static bool jpeg_size(FILE *f, unsigned *width, unsigned *height) {
  for (;;) {
    int c = getc(f);
    if (c != 0xFF)
      return false;
    while (c == 0xFF) // fill bytes
      c = getc(f);
    if (c == 0x01 || (c >= 0xD0 && c <= 0xD7)) // markers without data
      continue;
    uint8_t d[7];
    if (c == EOF || c == 0xD9 || c == 0xDA || fread(d, 1, 2, f) != 2)
      return false;
    long len = d[0] << 8 | d[1];
    if (c >= 0xC0 && c <= 0xCF && c != 0xC4 && c != 0xC8 && c != 0xCC) {
      if (fread(d, 1, 5, f) != 5)
        return false;
      *height = (unsigned)(d[1] << 8 | d[2]);
      *width = (unsigned)(d[3] << 8 | d[4]);
      return *width && *height;
    }
    if (len < 2 || fseek(f, len - 2, SEEK_CUR) != 0)
      return false;
  }
}

bool brj_picture_size(const char *path, unsigned *width, unsigned *height) {
  FILE *f = path ? fopen(path, "rb") : NULL;
  if (!f)
    return false;
  uint8_t d[24];
  bool ok = false;
  if (fread(d, 1, 2, f) == 2 && d[0] == 0xFF && d[1] == 0xD8)
    ok = jpeg_size(f, width, height);
  else if (fread(d + 2, 1, 22, f) == 22 && memcmp(d, "\x89PNG\r\n\x1a\n", 8) == 0) {
    *width = (unsigned)d[16] << 24 | (unsigned)d[17] << 16 | (unsigned)d[18] << 8 | d[19];
    *height = (unsigned)d[20] << 24 | (unsigned)d[21] << 16 | (unsigned)d[22] << 8 | d[23];
    ok = *width && *height;
  }
  fclose(f);
  return ok;
}
