// SPDX-License-Identifier: GPL-3.0-or-later
// Page filters (libbrj/filters.c). Equality with the Windows driver's own
// output is checked by tests/tools/test_windows_exact.py.
#include "filters.h"
#include "test.h"

#include <stdlib.h>
#include <string.h>

enum { W = 80, H = 60 };

// Ink-save of a W x H page made by px(x, y), as RGB lines.
static uint8_t (*save(uint8_t (*px)(int, int)))[3 * W] {
  static uint8_t out[H][3 * W];
  brj_page_t *in = brj_page_new(W, H, 300, 3);
  for (int y = 0; y < H; y++) {
    uint8_t line[3 * W];
    for (int x = 0; x < W; x++)
      memset(line + 3 * x, px(x, y), 3);
    brj_page_line(in, line);
  }
  brj_page_t *p = brj_filter_ink_save(in, 300, W, H);
  if (!p)
    abort();
  for (unsigned y = 0; y < H; y++)
    brj_page_rgb(p, y, 0, W, out[y]);
  brj_page_free(p);
  brj_page_free(in);
  return out;
}

static uint8_t white(int x, int y) { return (void)x, (void)y, 255; }
static uint8_t black(int x, int y) { return (void)x, (void)y, 0; }
static uint8_t line(int x, int y) { return (void)y, x == 40 || x == 41 ? 0 : 255; }

TEST(ink_save_keeps_white) {
  uint8_t(*o)[3 * W] = save(white);
  for (int y = 0; y < H; y++)
    for (int x = 0; x < 3 * W; x++)
      ASSERT_EQ_INT(o[y][x], 255);
}

// A solid area fades; Brother's never leaves it dark.
TEST(ink_save_fades_solid_areas) {
  uint8_t(*o)[3 * W] = save(black);
  ASSERT_TRUE(o[30][3 * 40] > 200);
  ASSERT_EQ_INT(o[30][3 * 40], o[30][3 * 40 + 1]);
  ASSERT_EQ_INT(o[30][3 * 40], o[0][0]); // the page's surroundings count as black
}

TEST(ink_save_keeps_thin_lines) {
  uint8_t(*o)[3 * W] = save(line);
  ASSERT_TRUE(o[30][3 * 40] < 40);
  ASSERT_EQ_INT(o[30][3 * 30], 255);
}

static brj_page_t *enhance(const brj_page_t *in, brj_enhance_t e, bool grey) {
  brj_page_t *p = brj_filter_enhance(in, 300, W, H, 20, &e, grey, false);
  if (!p)
    abort();
  return p;
}

// White left half, `rgb` right half.
static brj_page_t *half(uint8_t r, uint8_t g, uint8_t b) {
  brj_page_t *in = brj_page_new(W, H, 300, 3);
  uint8_t line[3 * W];
  memset(line, 255, sizeof line);
  for (int x = W / 2; x < W; x++)
    line[3 * x] = r, line[3 * x + 1] = g, line[3 * x + 2] = b;
  for (int y = 0; y < H; y++)
    brj_page_line(in, line);
  return in;
}

TEST(enhancement_keeps_black_and_white) {
  brj_page_t *in = half(0, 0, 0);
  brj_page_t *p = enhance(in, (brj_enhance_t){.density = 2, .red = 5}, false);
  uint8_t px[3];
  brj_page_rgb(p, 0, 0, 1, px);
  ASSERT_TRUE(px[0] == 255 && px[1] == 255 && px[2] == 255);
  brj_page_rgb(p, 0, W - 1, W, px);
  ASSERT_TRUE(px[0] == 0 && px[1] == 0 && px[2] == 0);
  brj_page_free(p);
  brj_page_free(in);
}

TEST(enhancement_density_moves_colours_from_grey) {
  brj_page_t *in = half(170, 110, 100);
  int spread[2];
  for (int i = 0; i < 2; i++) {
    brj_page_t *p = enhance(in, (brj_enhance_t){.density = i ? 2 : -2}, false);
    uint8_t px[3];
    brj_page_rgb(p, 5, W - 1, W, px);
    spread[i] = px[0] - px[2];
    brj_page_free(p);
  }
  ASSERT_TRUE(spread[1] > spread[0] + 10);
  brj_page_free(in);
}

TEST(enhancement_brightness) {
  brj_page_t *in = half(120, 120, 120);
  uint8_t dark[3], light[3];
  brj_page_t *p = enhance(in, (brj_enhance_t){.brightness = -20}, true);
  brj_page_rgb(p, 5, W - 1, W, dark);
  brj_page_free(p);
  p = enhance(in, (brj_enhance_t){.brightness = 20}, true);
  brj_page_rgb(p, 5, W - 1, W, light);
  brj_page_free(p);
  ASSERT_TRUE(light[0] > dark[0] + 10);
  brj_page_free(in);
}

// The pixel that counts for a band of 20 lines is in its first line on an
// upright page and in its last on a landscape one: Brother's driver counts
// before it turns the page (hbp.md §7.7).
static void corner_pixels(uint8_t first, uint8_t last, bool landscape, uint8_t px[3]) {
  brj_page_t *in = brj_page_new(W, H, 300, 3);
  uint8_t line[3 * W];
  memset(line, 120, sizeof line);
  for (int y = 0; y < H; y++) {
    memset(line, y % 20 == 0 ? first : y % 20 == 19 ? last : 200, 3);
    brj_page_line(in, line);
  }
  brj_page_t *p = brj_filter_enhance(in, 300, W, H, 20, &(brj_enhance_t){0}, false, landscape);
  if (!p)
    abort();
  brj_page_rgb(p, 5, W - 1, W, px);
  brj_page_free(p);
  brj_page_free(in);
}

TEST(enhancement_landscape_counts_the_last_line) {
  uint8_t upright[3], turned[3], other[3];
  corner_pixels(60, 180, false, upright);
  corner_pixels(180, 60, true, turned);
  corner_pixels(60, 180, true, other);
  ASSERT_TRUE(memcmp(upright, turned, 3) == 0);
  ASSERT_TRUE(memcmp(upright, other, 3) != 0);
}

RUN_TESTS()
