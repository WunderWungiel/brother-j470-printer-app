// SPDX-License-Identifier: GPL-3.0-or-later
// Band heights and the direction rule (hbp.md §7.0).
#include "hbp_band.h"
#include "hbp_direction.h"
#include "test.h"

#include <stdlib.h>

#define W 4820u // A4: 98 tiles of 49 pixels, the last one 67

TEST(band_heights) {
  static const unsigned t[][2] = {{6876, 344}, {6460, 240}, {4820, 88}, {4372, 96}};
  for (size_t i = 0; i < 4; i++)
    ASSERT_EQ_INT(brj_band_height(t[i][0]), t[i][1]);
}

// A pass of `rows` rows whose row y has the ink `sum` (C + M + Y, black k) on
// pixels [x0, x1) for y in [y0, y1).
static bool pass(bool two_sided, unsigned rows, unsigned y0, unsigned y1,
                 unsigned x0, unsigned x1, int ink, int k) {
  static brj_direction_t d;
  brj_direction_init(&d, W, two_sided);
  int16_t *v = calloc(W, 4 * sizeof *v), *none = calloc(W, 4 * sizeof *v);
  for (unsigned x = x0; x < x1; x++) {
    v[4 * x] = (int16_t)ink;
    v[4 * x + 3] = (int16_t)k;
  }
  for (unsigned y = 0; y < rows; y++) {
    const brj_ink_row_t r = {y >= y0 && y < y1 ? v : none, 0, W, y & 1};
    brj_direction_row(&d, &r, y == 0);
  }
  free(v);
  free(none);
  return brj_direction_take(&d, rows);
}

// Every limit, with ink just below and just above it, in a tile it covers.
// Tile row t holds rows 16t - 1 to 16t + 14: Brother counts a row at its first
// pixel, so the pixels after that are one row further on. The last rows of a
// pass fall outside the tiles, though its last tile is divided by 17 rows.
TEST(limits) {
  static const struct {
    bool two_sided;
    unsigned tile;
    int k;
    double limit;
  } t[] = {{false, 0, 0, 0.168298317},  {false, 0, 56, 0.042399576},
           {false, 5, 0, 0.175298247},  {false, 5, 56, 0.053399466},
           {false, 12, 0, 0.168298317}, {false, 12, 56, 0.042399576},
           {true, 0, 0, 0.15868413},    {true, 0, 56, 0.15278472},
           {true, 5, 0, 0.10988901},    {true, 12, 56, 0.15278472}};
  for (size_t i = 0; i < sizeof t / sizeof *t; i++) {
    unsigned y0 = t[i].tile ? 16 * t[i].tile - 1 : 0;
    unsigned y1 = 16 * t[i].tile + 15;
    unsigned n = t[i].tile == 12 ? 17 : 16;
    // Pixels 98..146 are tile column 2.
    double full = t[i].limit * n * 49 * 3069 / ((y1 - y0) * 49);
    ASSERT_TRUE(!pass(t[i].two_sided, 209, y0, y1, 98, 147, (int)full - 1, t[i].k));
    ASSERT_TRUE(pass(t[i].two_sided, 209, y0, y1, 98, 147, (int)full + 2, t[i].k));
  }
}

// 210-row passes (borderless) divide the last tile by 18 rows.
TEST(last_tile_of_210_rows) {
  int ink = (int)(0.168298317 * 17.5 * 3069 / 16);
  ASSERT_TRUE(pass(false, 209, 191, 207, 98, 147, ink, 0));
  ASSERT_TRUE(!pass(false, 210, 191, 207, 98, 147, ink, 0));
}

// The last column is divided by its 67 pixels but counts only 49 of them.
TEST(last_column) {
  int ink = (int)(0.175298247 * 3069 * 67 / 49);
  ASSERT_TRUE(pass(false, 209, 79, 95, W - 67, W, ink + 2, 0));
  ASSERT_TRUE(!pass(false, 209, 79, 95, W - 67, W, ink - 1, 0));
  ASSERT_TRUE(!pass(false, 209, 79, 95, W - 18, W, 3069, 0));
}

// Rows of white bands are not reported; the count goes on without them. And
// a pass starts from nothing.
TEST(rows_start_with_the_pass) {
  static brj_direction_t d;
  brj_direction_init(&d, W, false);
  int16_t *v = calloc(W, 4 * sizeof *v);
  for (unsigned x = 0; x < W; x++)
    v[4 * x] = 1000;
  const brj_ink_row_t r = {v, 0, W, false};
  for (int i = 0; i < 16; i++)
    brj_direction_row(&d, &r, i == 0);
  ASSERT_TRUE(brj_direction_take(&d, 209));
  ASSERT_TRUE(!brj_direction_take(&d, 209));
  free(v);
}

RUN_TESTS()
