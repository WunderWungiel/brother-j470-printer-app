// SPDX-License-Identifier: GPL-3.0-or-later
// Error-diffusion halftoning and packing (libbrj/halftone.c, hbp.md §4.3).
#include "halftone.h"
#include "test.h"

#include <stdint.h>
#include <stdlib.h>

#define W 600

static unsigned field(const uint8_t *row, unsigned bits, unsigned i) {
  unsigned ppb = 8 / bits;
  unsigned shift = 8 - bits * (i % ppb + 1);
  return (row[i / ppb] >> shift) & ((1u << bits) - 1);
}

TEST(ht_zero) {
  unsigned cfg[2][2] = {{4, 4}, {3, 2}};
  for (int k = 0; k < 2; k++) {
    brj_halftone_t *h = brj_halftone_new(W, cfg[k][0], cfg[k][1]);
    ASSERT_TRUE(h != NULL);
    uint8_t in[W] = {0}, out[W];
    memset(out, 0xAA, sizeof out);
    for (int y = 0; y < 4; y++)
      ASSERT_TRUE(!brj_halftone_row(h, in, out));
    for (unsigned i = 0; i < W * cfg[k][1] / 8; i++)
      ASSERT_EQ_INT(out[i], 0);
    brj_halftone_free(h);
  }
}

TEST(ht_full) {
  uint8_t in[W], out[W];
  memset(in, 255, sizeof in);
  brj_halftone_t *h = brj_halftone_new(W, 4, 4);
  for (int y = 0; y < 3; y++) {
    ASSERT_TRUE(brj_halftone_row(h, in, out));
    for (unsigned i = 0; i < W / 2; i++)
      ASSERT_EQ_INT(out[i], 0x44);
  }
  brj_halftone_free(h);
  h = brj_halftone_new(W, 3, 2);
  for (int y = 0; y < 3; y++) {
    ASSERT_TRUE(brj_halftone_row(h, in, out));
    for (unsigned i = 0; i < W / 4; i++)
      ASSERT_EQ_INT(out[i], 0xFF);
  }
  brj_halftone_free(h);
}

TEST(ht_mean_preserved) {
  unsigned cfg[2][2] = {{4, 4}, {3, 2}};
  for (int k = 0; k < 2; k++) {
    unsigned levels = cfg[k][0], bits = cfg[k][1];
    brj_halftone_t *h = brj_halftone_new(W, levels, bits);
    uint8_t in[W], out[W];
    memset(in, 100, sizeof in);
    unsigned long sum = 0;
    for (int y = 0; y < 64; y++) {
      brj_halftone_row(h, in, out);
      for (unsigned i = 0; i < W; i++)
        sum += field(out, bits, i);
    }
    double mean = (double)sum / (64.0 * W) * 255.0 / levels;
    if (mean < 99.0 || mean > 101.0)
      TEST_FAIL_("levels %u: mean %.3f", levels, mean);
    brj_halftone_free(h);
  }
}

TEST(ht_levels_range) {
  unsigned cfg[2][2] = {{4, 4}, {3, 2}};
  srand(1);
  for (int k = 0; k < 2; k++) {
    unsigned levels = cfg[k][0], bits = cfg[k][1];
    brj_halftone_t *h = brj_halftone_new(W, levels, bits);
    uint8_t in[W], out[W];
    for (int y = 0; y < 32; y++) {
      for (unsigned i = 0; i < W; i++)
        in[i] = (uint8_t)(rand() & 0xFF);
      brj_halftone_row(h, in, out);
      for (unsigned i = 0; i < W; i++)
        ASSERT_TRUE(field(out, bits, i) <= levels);
    }
    brj_halftone_free(h);
  }
}

TEST(ht_deterministic) {
  uint8_t in[W], a[W], b[W];
  for (unsigned i = 0; i < W; i++)
    in[i] = (uint8_t)(i * 7);
  brj_halftone_t *h1 = brj_halftone_new(W, 4, 4), *h2 = brj_halftone_new(W, 4, 4);
  for (int y = 0; y < 8; y++) {
    brj_halftone_row(h1, in, a);
    brj_halftone_row(h2, in, b);
    ASSERT_TRUE(memcmp(a, b, W / 2) == 0);
  }
  brj_halftone_free(h1);
  brj_halftone_free(h2);
}

// Odd width: the last byte's unused fields are 0 and nothing past
// ceil(width * bits / 8) is written.
TEST(ht_odd_width_padding) {
  uint8_t in[5], out[4];
  memset(in, 255, sizeof in);
  memset(out, 0xEE, sizeof out);
  brj_halftone_t *h = brj_halftone_new(5, 4, 4);
  ASSERT_TRUE(brj_halftone_row(h, in, out));
  ASSERT_EQ_INT(out[0], 0x44);
  ASSERT_EQ_INT(out[1], 0x44);
  ASSERT_EQ_INT(out[2], 0x40);
  ASSERT_EQ_INT(out[3], 0xEE);
  brj_halftone_free(h);
  h = brj_halftone_new(5, 3, 2);
  memset(out, 0xEE, sizeof out);
  ASSERT_TRUE(brj_halftone_row(h, in, out));
  ASSERT_EQ_INT(out[0], 0xFF);
  ASSERT_EQ_INT(out[1], 0xC0);
  ASSERT_EQ_INT(out[2], 0xEE);
  brj_halftone_free(h);
}

// Ink 0 stays paper white even next to dark areas: no diffused dots leak
// into it (and so no extra passes in the writer).
TEST(ht_white_stays_white) {
  brj_halftone_t *h = brj_halftone_new(W, 4, 4);
  uint8_t in[W], out[W];
  for (unsigned i = 0; i < W; i++)
    in[i] = i < W / 2 ? 90 : 0;
  for (int y = 0; y < 16; y++) {
    brj_halftone_row(h, in, out);
    for (unsigned i = W / 2; i < W; i++)
      ASSERT_EQ_INT(field(out, 4, i), 0);
  }
  memset(in, 0, sizeof in);
  ASSERT_TRUE(!brj_halftone_row(h, in, out));
  brj_halftone_free(h);
}

TEST(ht_bad_args) {
  ASSERT_TRUE(brj_halftone_new(0, 4, 4) == NULL);
  ASSERT_TRUE(brj_halftone_new(10, 4, 2) == NULL); // 4 levels need 3 bits
  ASSERT_TRUE(brj_halftone_new(10, 3, 3) == NULL);
}

RUN_TESTS()
