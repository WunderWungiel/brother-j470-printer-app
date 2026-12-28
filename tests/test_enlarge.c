// SPDX-License-Identifier: GPL-3.0-or-later
#include "enlarge.h"
#include "test.h"

#include <stdlib.h>
#include <string.h>

typedef struct {
  unsigned width, rows, stop;
  uint8_t d[64][64];
} out_t;

static bool take(void *ctx, const uint8_t *line) {
  out_t *o = ctx;
  if (o->rows == 64 || (o->stop && o->rows == o->stop))
    return false;
  memcpy(o->d[o->rows++], line, o->width);
  return true;
}

// Enlarges a page whose pixel (x, y), channel k is at(x, y) + k.
static bool run(unsigned w, unsigned h, unsigned W, unsigned H, unsigned ch,
                unsigned (*at)(unsigned, unsigned), out_t *o) {
  brj_enlarge_t *e = brj_enlarge_new(w, h, W, H, ch);
  if (!e)
    return false;
  o->width = W * ch;
  bool ok = true;
  for (unsigned y = 0; y < h && ok; y++) {
    uint8_t line[64];
    for (unsigned x = 0; x < w; x++)
      for (unsigned k = 0; k < ch; k++)
        line[x * ch + k] = (uint8_t)(at(x, y) + k);
    ok = brj_enlarge_line(e, line, take, o);
  }
  brj_enlarge_free(e);
  return ok;
}

static unsigned solid(unsigned x, unsigned y) { return (void)x, (void)y, 7; }
static unsigned across(unsigned x, unsigned y) { return (void)y, 10 * x; }
static unsigned down(unsigned x, unsigned y) { return (void)x, 10 * y; }
static unsigned both(unsigned x, unsigned y) { return 10 * x + y; }

TEST(enlarge_solid_fills_every_pixel) {
  out_t o = {0};
  ASSERT_TRUE(run(10, 14, 13, 16, 3, solid, &o));
  ASSERT_EQ_INT(o.rows, 16);
  for (unsigned y = 0; y < 16; y++)
    for (unsigned x = 0; x < 13 * 3; x++)
      ASSERT_EQ_INT(o.d[y][x], 7 + x % 3);
}

TEST(enlarge_same_size_changes_nothing) {
  out_t o = {0};
  ASSERT_TRUE(run(9, 6, 9, 6, 1, both, &o));
  ASSERT_EQ_INT(o.rows, 6);
  for (unsigned y = 0; y < 6; y++)
    for (unsigned x = 0; x < 9; x++)
      ASSERT_EQ_INT(o.d[y][x], both(x, y));
}

// Twice the size: output pixel X lies at (X + 0.5) / 2 - 0.5.
TEST(enlarge_interpolates) {
  static const int want[8] = {0, 3, 8, 13, 18, 23, 28, 30};
  out_t o = {0};
  ASSERT_TRUE(run(4, 4, 8, 8, 1, across, &o));
  for (unsigned i = 0; i < 8; i++)
    ASSERT_EQ_INT(o.d[5][i], want[i]);
  o = (out_t){0};
  ASSERT_TRUE(run(4, 4, 8, 8, 1, down, &o));
  ASSERT_EQ_INT(o.rows, 8);
  for (unsigned i = 0; i < 8; i++)
    ASSERT_EQ_INT(o.d[i][5], want[i]);
}

// The wider direction decides; the other loses the same on both sides.
TEST(enlarge_keeps_proportions) {
  out_t o = {0};
  ASSERT_TRUE(run(4, 8, 8, 8, 1, down, &o)); // twice as large, 4 of 16 cut off
  ASSERT_EQ_INT(o.rows, 8);
  ASSERT_EQ_INT(o.d[0][0], 18);
  ASSERT_EQ_INT(o.d[7][0], 53); // 52.5
  o = (out_t){0};
  ASSERT_TRUE(run(8, 4, 8, 8, 1, across, &o));
  ASSERT_EQ_INT(o.d[0][0], 18);
  ASSERT_EQ_INT(o.d[0][7], 53);
}

TEST(enlarge_refuses) {
  ASSERT_TRUE(!brj_enlarge_new(4, 4, 3, 8, 1));
  ASSERT_TRUE(!brj_enlarge_new(4, 4, 8, 3, 1));
  ASSERT_TRUE(!brj_enlarge_new(0, 4, 8, 8, 1));
  ASSERT_TRUE(!brj_enlarge_new(4, 4, 8, 8, 2));
  out_t o = {.stop = 3};
  ASSERT_TRUE(!run(4, 4, 8, 8, 1, solid, &o)); // the receiver failed
}

RUN_TESTS()
