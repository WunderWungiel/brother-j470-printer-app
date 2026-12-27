// SPDX-License-Identifier: GPL-3.0-or-later
#include "filters.h"

#include "ink_tables.h"

#include <stdlib.h>
#include <string.h>

enum { REACH = 9, BOX = 2 * REACH + 1 };

// Mean of the inverted line over BOX pixels, for all three colours. Beyond
// the ends counts as black.
static void blur_line(const uint8_t *rgb, unsigned width, uint8_t *out) {
  for (int c = 0; c < 3; c++) {
    unsigned sum = 0;
    for (int x = -REACH; x <= REACH; x++)
      sum += x < 0 || x >= (int)width ? 255 : 255 - rgb[3 * x + c];
    for (int x = 0; x < (int)width; x++) {
      out[3 * x + c] = (uint8_t)(sum / BOX);
      int gone = x - REACH, next = x + REACH + 1;
      sum -= gone < 0 ? 255 : 255 - rgb[3 * gone + c];
      sum += next >= (int)width ? 255 : 255 - rgb[3 * next + c];
    }
  }
}

// Brother's "colour dodge": how much of the pixel stands out from around it.
static uint8_t dodge(uint8_t px, uint8_t around) {
  if (px + around >= 255)
    return brj_ink_save_tone[255];
  return brj_ink_save_tone[(int)((float)(px * 255) * brj_ink_save_part[around])];
}

static void save_line(const uint8_t *rgb, const unsigned *sums, unsigned width,
                      uint8_t *out) {
  for (unsigned x = 0; x < width; x++, rgb += 3, sums += 3, out += 3) {
    int lighter = 0;
    for (int c = 0; c < 3; c++)
      lighter += dodge(rgb[c], (uint8_t)(sums[c] / BOX)) - rgb[c];
    lighter = lighter > 0 ? lighter * 338 >> 10 : 0; // a third
    for (int c = 0; c < 3; c++) {
      int v = rgb[c] + lighter;
      out[c] = v < 255 ? brj_ink_save_light[v] : 255;
    }
  }
}

// Reads a line; Brother's filter takes 0 as 1.
static void read_line(const brj_page_t *in, unsigned y, unsigned width, uint8_t *rgb) {
  brj_page_rgb(in, y, 0, width, rgb);
  for (size_t i = 0; i < 3 * (size_t)width; i++)
    rgb[i] += !rgb[i];
}

brj_page_t *brj_filter_ink_save(const brj_page_t *in, unsigned dpi,
                                unsigned width, unsigned height) {
  const size_t n = 3 * (size_t)width;
  brj_page_t *page = brj_page_new(width, height, dpi, 3);
  uint8_t *ring = malloc(BOX * n), *rgb = malloc(2 * n);
  unsigned *sums = malloc(n * sizeof *sums);
  bool ok = page && ring && rgb && sums;
  if (ok) {
    memset(ring, 0xFF, BOX * n);
    for (size_t i = 0; i < n; i++)
      sums[i] = BOX * 255;
  }
  // Line y needs the lines up to y + REACH; ring[y % BOX] holds line y blurred.
  for (unsigned next = 0; ok && next < height + REACH; next++) {
    uint8_t *slot = ring + next % BOX * n;
    for (size_t i = 0; i < n; i++)
      sums[i] -= slot[i];
    if (next < height) {
      read_line(in, next, width, rgb);
      blur_line(rgb, width, slot);
    } else
      memset(slot, 0xFF, n);
    for (size_t i = 0; i < n; i++)
      sums[i] += slot[i];
    if (next >= REACH) {
      read_line(in, next - REACH, width, rgb);
      save_line(rgb, sums, width, rgb + n);
      ok = brj_page_line(page, rgb + n);
    }
  }
  free(ring);
  free(rgb);
  free(sums);
  if (!ok) {
    brj_page_free(page);
    return NULL;
  }
  return page;
}
