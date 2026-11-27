#include "test.h"
#include "raster_util.h"

TEST(rotate_2x2_rgb) {
  // [A B / C D] at 3 bytes per pixel.
  unsigned char page[] = {
      0xA0, 0xA1, 0xA2,  0xB0, 0xB1, 0xB2,
      0xC0, 0xC1, 0xC2,  0xD0, 0xD1, 0xD2};
  static const unsigned char want[] = {
      0xD0, 0xD1, 0xD2,  0xC0, 0xC1, 0xC2,
      0xB0, 0xB1, 0xB2,  0xA0, 0xA1, 0xA2};
  brj_rotate_page_180(page, 2, 2, 3);
  ASSERT_TRUE(memcmp(page, want, sizeof(want)) == 0);
}

TEST(rotate_odd_1x3_gray) {
  // One row of three 1-byte pixels; the middle one stays put.
  unsigned char page[] = {1, 2, 3};
  brj_rotate_page_180(page, 3, 1, 1);
  ASSERT_EQ_INT(page[0], 3);
  ASSERT_EQ_INT(page[1], 2);
  ASSERT_EQ_INT(page[2], 1);
}

TEST(rotate_3x3_rgb_center_fixed) {
  // Odd pixel count overall: the centre pixel must not be swapped with itself
  // incorrectly, and the whole page reverses pixel order.
  unsigned char page[27];
  for (unsigned i = 0; i < 9; i++)
    page[i * 3] = page[i * 3 + 1] = page[i * 3 + 2] = (unsigned char)i;
  brj_rotate_page_180(page, 3, 3, 3);
  for (unsigned i = 0; i < 9; i++) {
    ASSERT_EQ_INT(page[i * 3], 8 - i);
    ASSERT_EQ_INT(page[i * 3 + 2], 8 - i);
  }
}

RUN_TESTS()
