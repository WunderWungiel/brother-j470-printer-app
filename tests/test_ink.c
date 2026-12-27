// SPDX-License-Identifier: GPL-3.0-or-later
// Pixels to ink with the Windows driver's tables (libbrj/ink.c).
#include "ink.h"
#include "test.h"

static const brj_ink_set_t *const normal = &brj_ink_plain[1][0][1];

static void one(const brj_ink_t *ink, brj_ink_use_t use, uint8_t r, uint8_t g,
                uint8_t b, int16_t out[4]) {
  brj_ink_line(ink, use, (const uint8_t[3]){r, g, b}, 1, (int16_t(*)[4])out);
}

TEST(white_and_black) {
  brj_ink_t ink;
  brj_ink_init(&ink, normal);
  int16_t v[4];
  for (int white = 254; white < 256; white++) { // Brother prints 254 as white
    one(&ink, BRJ_INK_COLOR, (uint8_t)white, (uint8_t)white, (uint8_t)white, v);
    for (int i = 0; i < 4; i++)
      ASSERT_EQ_INT(v[i], 0);
  }
  one(&ink, BRJ_INK_COLOR, 0, 0, 0, v);
  ASSERT_TRUE(v[3] > 850);
}

TEST(total_stays_below_the_limit) {
  for (int at = 0; at < 3 * 4 * 3; at++) {
      brj_ink_t ink;
      brj_ink_init(&ink, &brj_ink_plain[at / 12][at / 3 % 4][at % 3]);
      for (int r = 0; r < 256; r += 15)
        for (int g = 0; g < 256; g += 15)
          for (int b = 0; b < 256; b += 15) {
            int16_t v[4];
            one(&ink, BRJ_INK_COLOR, (uint8_t)r, (uint8_t)g, (uint8_t)b, v);
            int sum = 0;
            for (int i = 0; i < 4; i++) {
              ASSERT_TRUE(v[i] >= 0 && v[i] <= 1023);
              sum += v[i];
            }
            ASSERT_TRUE(sum <= ink.set->limit);
          }
    }
}

TEST(paper_without_black_ink) {
  for (int paper = 1; paper < 4; paper++) // glossy, high gloss, transparency
    for (int kind = 0; kind < 3; kind++) {
      brj_ink_t ink;
      brj_ink_init(&ink, &brj_ink_special[paper][1][kind]);
      int16_t v[4];
      one(&ink, BRJ_INK_COLOR, 0, 0, 0, v);
      ASSERT_EQ_INT(v[3], 0);
      ASSERT_TRUE(v[0] + v[1] + v[2] > ink.set->limit / 2);
      ASSERT_TRUE(v[0] + v[1] + v[2] <= ink.set->limit);
    }
}

TEST(black_alone) {
  brj_ink_t ink;
  brj_ink_init(&ink, normal);
  int16_t v[4];
  one(&ink, BRJ_INK_BLACK, 200, 30, 90, v);
  ASSERT_EQ_INT(v[0] + v[1] + v[2], 0);
  ASSERT_TRUE(v[3] > 0);
}

TEST(repeated_pixels_match_single_ones) {
  brj_ink_t ink;
  brj_ink_init(&ink, normal);
  static const uint8_t line[12] = {10, 20, 30, 10, 20, 30, 200, 100, 50, 10, 20, 30};
  int16_t got[4][4], want[4];
  brj_ink_line(&ink, BRJ_INK_COLOR, line, 4, got);
  for (int i = 0; i < 4; i++) {
    one(&ink, BRJ_INK_COLOR, line[3 * i], line[3 * i + 1], line[3 * i + 2], want);
    ASSERT_TRUE(memcmp(got[i], want, sizeof want) == 0);
  }
}

RUN_TESTS()
