// SPDX-License-Identifier: GPL-3.0-or-later
// The input page and the printable area on it (libbrj/page.c).
#include "page.h"
#include "test.h"

#include <stdlib.h>

// A white grey page with pixels [x0, x1) x [y0, y1) at value v.
static brj_page_t *box(unsigned w, unsigned h, unsigned dpi, unsigned x0,
                       unsigned x1, unsigned y0, unsigned y1, uint8_t v) {
  brj_page_t *p = brj_page_new(w, h, dpi, 1);
  uint8_t *line = malloc(w);
  for (unsigned y = 0; y < h; y++) {
    memset(line, 255, w);
    if (y >= y0 && y < y1)
      memset(line + x0, v, x1 - x0);
    if (!brj_page_line(p, line))
      abort();
  }
  free(line);
  return p;
}

static int at(const brj_page_t *p, unsigned x, unsigned y) {
  uint8_t rgb[3];
  brj_page_rgb(p, y, x, x + 1, rgb);
  return rgb[0] == rgb[1] && rgb[1] == rgb[2] ? rgb[0] : -1;
}

static bool extent_is(const brj_page_t *p, unsigned top, unsigned end,
                      unsigned l, unsigned r) {
  unsigned a, b;
  return brj_page_extent(p, top, end, &a, &b) && a == l && b == r;
}

TEST(same_resolution) {
  brj_page_t *p = box(100, 80, 600, 30, 50, 20, 40, 7);
  brj_page_area(p, 10, 5, 600, 60, 60);
  ASSERT_EQ_INT(at(p, 19, 15), 255);
  ASSERT_EQ_INT(at(p, 20, 15), 7);
  ASSERT_EQ_INT(at(p, 39, 34), 7);
  ASSERT_EQ_INT(at(p, 39, 35), 255);
  ASSERT_TRUE(extent_is(p, 0, 60, 20, 40));
  unsigned l, r;
  ASSERT_TRUE(!brj_page_extent(p, 0, 15, &l, &r));
  brj_page_free(p);
}

// The area is larger than the page on every side: outside it is white.
TEST(area_past_the_page) {
  brj_page_t *p = box(100, 80, 600, 0, 100, 0, 80, 7);
  brj_page_area(p, -10, -20, 600, 130, 120);
  ASSERT_EQ_INT(at(p, 9, 20), 255);
  ASSERT_EQ_INT(at(p, 10, 19), 255);
  ASSERT_EQ_INT(at(p, 10, 20), 7);
  ASSERT_EQ_INT(at(p, 109, 99), 7);
  ASSERT_EQ_INT(at(p, 110, 99), 255);
  ASSERT_EQ_INT(at(p, 109, 100), 255);
  ASSERT_TRUE(extent_is(p, 0, 120, 10, 110));
  brj_page_free(p);
}

// Content past the area is cut, and does not count as ink at its edge.
TEST(area_cuts_content) {
  brj_page_t *p = box(100, 80, 600, 0, 100, 0, 80, 7);
  brj_page_area(p, 20, 20, 600, 40, 40);
  ASSERT_TRUE(extent_is(p, 0, 40, 0, 40));
  brj_page_free(p);
  p = box(100, 80, 600, 5, 10, 30, 31, 7);
  brj_page_area(p, 20, 20, 600, 40, 40);
  unsigned l, r;
  ASSERT_TRUE(!brj_page_extent(p, 0, 40, &l, &r));
  brj_page_free(p);
}

// The same box at 300 and 600 dpi lands in the same place.
TEST(resolutions_agree) {
  brj_page_t *lo = box(400, 400, 300, 50, 350, 60, 300, 7);
  brj_page_t *hi = box(800, 800, 600, 100, 700, 120, 600, 7);
  brj_page_area(lo, 68, 68, 600, 700, 700);
  brj_page_area(hi, 68, 68, 600, 700, 700);
  for (unsigned y = 0; y < 700; y += 7)
    for (unsigned x = 0; x < 700; x += 7)
      ASSERT_EQ_INT(at(lo, x, y), at(hi, x, y));
  ASSERT_TRUE(extent_is(lo, 0, 700, 32, 632));
  ASSERT_TRUE(extent_is(hi, 0, 700, 32, 632));
  // And for an area at 300 dpi, where 600 dpi input is averaged.
  brj_page_area(lo, 34, 34, 300, 350, 350);
  brj_page_area(hi, 34, 34, 300, 350, 350);
  for (unsigned y = 0; y < 350; y += 3)
    for (unsigned x = 0; x < 350; x += 3)
      ASSERT_EQ_INT(at(lo, x, y), at(hi, x, y));
  ASSERT_TRUE(extent_is(hi, 0, 350, 16, 316));
  brj_page_free(lo);
  brj_page_free(hi);
}

TEST(average_of_four) {
  brj_page_t *p = box(8, 8, 600, 3, 4, 2, 3, 55); // one pixel in the block
  brj_page_area(p, 0, 0, 300, 4, 4);
  ASSERT_EQ_INT(at(p, 1, 1), (55 + 3 * 255 + 2) / 4);
  ASSERT_EQ_INT(at(p, 2, 1), 255);
  ASSERT_TRUE(extent_is(p, 0, 4, 1, 2));
  brj_page_free(p);
}

TEST(short_page_and_bad_arguments) {
  brj_page_t *p = brj_page_new(4, 4, 600, 3);
  uint8_t line[12] = {0};
  ASSERT_TRUE(brj_page_line(p, line));
  ASSERT_EQ_INT(at(p, 3, 0), 0);
  ASSERT_EQ_INT(at(p, 3, 1), 255); // never arrived
  brj_page_free(p);
  ASSERT_TRUE(brj_page_new(4, 4, 450, 3) == NULL);
  ASSERT_TRUE(brj_page_new(4, 4, 600, 2) == NULL);
  ASSERT_TRUE(brj_page_new(0, 4, 600, 3) == NULL);
}

RUN_TESTS()
