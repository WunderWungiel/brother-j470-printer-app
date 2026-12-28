// SPDX-License-Identifier: GPL-3.0-or-later
#define _POSIX_C_SOURCE 200809L
#include "test.h"
#include "raster_util.h"
#include <stdlib.h>
#include <unistd.h>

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

TEST(halve_line_rgb_odd_width) {
  // 3 RGB pixels per row -> 2; the odd last column averages with itself.
  static const unsigned char a[] = {0, 10, 20,  100, 110, 120,  200, 201, 202};
  static const unsigned char b[] = {2, 12, 22,  102, 112, 122,  202, 203, 204};
  unsigned char out[6];
  brj_halve_line(a, b, 3, 3, out);
  // (0+100+2+102)/4 = 51, (10+110+12+112)/4 = 61, (20+120+22+122)/4 = 71
  ASSERT_EQ_INT(out[0], 51);
  ASSERT_EQ_INT(out[1], 61);
  ASSERT_EQ_INT(out[2], 71);
  ASSERT_EQ_INT(out[3], 201);
  ASSERT_EQ_INT(out[4], 202);
  ASSERT_EQ_INT(out[5], 203);
}

TEST(halve_line_gray_rounds) {
  static const unsigned char a[] = {255, 254};
  static const unsigned char b[] = {255, 255};
  unsigned char out[1];
  brj_halve_line(a, b, 2, 1, out);
  ASSERT_EQ_INT(out[0], 255);  // (1019 + 2) / 4
}

TEST(halve_header_600_to_300) {
  cups_page_header2_t h, o;
  ASSERT_TRUE(cupsRasterInitPWGHeader(&h, pwgMediaForPWG("iso_a4_210x297mm"),
                                      "srgb_8", 600, 600, "one-sided", NULL));
  h.cupsWidth = 4961;  // odd
  h.cupsBytesPerLine = 4961 * 3;
  ASSERT_TRUE(brj_halve_header(&h, &o));
  ASSERT_EQ_INT(o.HWResolution[0], 300);
  ASSERT_EQ_INT(o.HWResolution[1], 300);
  ASSERT_EQ_INT(o.cupsWidth, 2481);
  ASSERT_EQ_INT(o.cupsHeight, (h.cupsHeight + 1) / 2);
  ASSERT_EQ_INT(o.cupsBytesPerLine, 2481 * 3);
  ASSERT_EQ_INT(o.cupsColorSpace, CUPS_CSPACE_SRGB);
}

TEST(halve_header_rejects_non_8bit) {
  cups_page_header2_t h, o;
  ASSERT_TRUE(cupsRasterInitPWGHeader(&h, pwgMediaForPWG("iso_a4_210x297mm"),
                                      "black_1", 600, 600, "one-sided", NULL));
  ASSERT_TRUE(!brj_halve_header(&h, &o));
}

static bool size_of(const void *data, size_t len, unsigned *w, unsigned *h) {
  char path[] = "/tmp/brj-picture-XXXXXX";
  int fd = mkstemp(path);
  bool ok = fd >= 0 && write(fd, data, len) == (ssize_t)len &&
            brj_picture_size(path, w, h);
  close(fd);
  unlink(path);
  return ok;
}

TEST(picture_size) {
  static const char png[] = "\x89PNG\r\n\x1a\n\0\0\0\rIHDR\0\0\x01\x02\0\0\0\x03";
  // A thumbnail's frame inside APP1 is not the picture's.
  static const char jpeg[] = "\xff\xd8\xff\xe1\0\x0b\xff\xc0\0\x0b\x08\0\x09\0\x09"
                             "\xff\xff\xc2\0\x0b\x08\x01\x02\x03\x04";
  unsigned w = 0, h = 0;
  ASSERT_TRUE(size_of(png, sizeof png - 1, &w, &h));
  ASSERT_EQ_INT(w, 0x102);
  ASSERT_EQ_INT(h, 3);
  ASSERT_TRUE(size_of(jpeg, sizeof jpeg - 1, &w, &h));
  ASSERT_EQ_INT(w, 0x304);
  ASSERT_EQ_INT(h, 0x102);
  for (size_t n = 0; n < sizeof png - 1; n++)
    ASSERT_TRUE(!size_of(png, n, &w, &h));
  for (size_t n = 0; n < sizeof jpeg - 1; n++)
    ASSERT_TRUE(!size_of(jpeg, n, &w, &h));
  ASSERT_TRUE(!size_of("GIF89a, and then some more bytes", 32, &w, &h));
  ASSERT_TRUE(!brj_picture_size(NULL, &w, &h));
}

RUN_TESTS()
