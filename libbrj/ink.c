// SPDX-License-Identifier: GPL-3.0-or-later
// Tests: tests/test_ink.c, and byte for byte against captures of the Windows
// driver in tests/tools/test_windows_exact.py.
//
// Integer widths, truncations and evaluation order follow Brother's code:
// changing any of them changes dots.
#include "ink.h"

#include <pthread.h>
#include <string.h>

enum { INK_MAX = 1023 };

const brj_ink_set_t *brj_ink_set_for(const brj_hbp_settings_t *s) {
  brj_paper_t paper = s->type ? s->type->paper : BRJ_PAPER_PLAIN;
  // Greys mixed from several inks need no colour matching.
  int colors = s->grey || s->colors == BRJ_COLORS_NONE ? 2
               : s->colors == BRJ_COLORS_VIVID         ? 1
                                                       : 0;
  if (paper == BRJ_PAPER_PLAIN) {
    if (s->mode > BRJ_MODE_PHOTO)
      return NULL;
    // Brother's driver knows an envelope's ink by its size: custom ones get
    // plain paper's.
    int kind = s->duplex_mode == 2 && !s->slow_drying              ? 3
               : s->duplex != BRJ_DUPLEX_NONE || s->slow_drying ? 2
                                                    : s->size.envelope && !s->layout.custom_width;
    return &brj_ink_plain[s->mode - BRJ_MODE_DRAFT][kind][colors];
  }
  if (s->mode < BRJ_MODE_SMALL)
    return NULL;
  static const int family[] = {
      [BRJ_PAPER_INKJET] = 0, [BRJ_PAPER_MATTE] = 0, [BRJ_PAPER_GLOSSY] = 1,
      [BRJ_PAPER_HIGH_GLOSS] = 2, [BRJ_PAPER_TRANSPARENCY] = 3};
  const brj_ink_set_t *set = &brj_ink_special[family[paper]]
                                             [s->mode - BRJ_MODE_SMALL][colors];
  return set->grid ? set : NULL;
}

static uint16_t resample(const uint16_t *t, int i) {
  float f = ((float)i / 1023.0f) * 255.0f;
  unsigned u = (unsigned)f;
  f -= (float)u;
  if (f == 0.0f || u + 1 > 255)
    return (uint16_t)(((float)t[u] * 1023.0f) / 65535.0f);
  float a = t[u], b = t[u + 1];
  return (uint16_t)((((1.0f - f) * a + b * f) * 1023.0f) / 65535.0f);
}

void brj_ink_init(brj_ink_t *ink, const brj_ink_set_t *set) {
  ink->set = set;
  for (int i = 0; i < 1024; i++) {
    ink->cmy[i] = resample(set->cmy, i);
    ink->k[i] = resample(set->k, i);
  }
  for (int i = 0; i < 256; i++)
    ink->mono[i] = (int16_t)(((float)set->mono[i] * 1023.0f) / 65535.0f);
}

// Weights of a lattice cell's corners: sum, then one each; [b][g][r]. Built
// once. Corner k: bit 2 = next r, bit 1 = next b, bit 0 = next g.
static uint16_t weights[4913][9];
static pthread_once_t weights_once = PTHREAD_ONCE_INIT;

static void build_weights(void) {
  for (int i = 0; i < 4913; i++) {
    // Tetrahedral interpolation: walk from corner 0 to 7 along the largest
    // remaining fraction.
    int v[3] = {i % 17, i / 17 % 17, i / 289}, bit[3] = {4, 1, 2};
    for (int pass = 0; pass < 2; pass++)
      for (int j = 0; j < 2; j++)
        if (v[j] < v[j + 1]) {
          int t = v[j];
          v[j] = v[j + 1], v[j + 1] = t;
          t = bit[j];
          bit[j] = bit[j + 1], bit[j + 1] = t;
        }
    int hi = 16, corner = 0;
    for (int j = 0; j < 4; j++) {
      int lo = j < 3 ? v[j] : 0;
      weights[i][1 + corner] += (uint16_t)((hi - lo) * 8192 / 3);
      hi = lo;
      if (j < 3)
        corner |= bit[j];
    }
    for (int k = 0; k < 8; k++) {
      weights[i][1 + k] -= brj_ink_weight_fix[i] >> k & 1;
      weights[i][0] += weights[i][1 + k];
    }
  }
}

// Colour pages count 254 as white; greys made of four inks do not.
static int white(int v) { return v == 254 ? 255 : v; }

static int luminance(int r, int g, int b) {
  return (59 * g + 11 * b + 30 * r) / 100;
}

static void rgb_to_cmyk(const brj_ink_t *ink, int r, int g, int b,
                        int16_t out[4]) {
  static const int corner[8] = {0, 17, 1, 18, 289, 306, 290, 307};
  int t[4];
  if (r + g + b == 0 || r + g + b == 765) {
    const uint16_t *e = ink->set->grid[r ? 4912 : 0];
    for (int i = 0; i < 4; i++)
      t[i] = e[i];
  } else {
    int fr = (r & 15) + (r == 255), fg = (g & 15) + (g == 255),
        fb = (b & 15) + (b == 255);
    const uint16_t *w = weights[(fb * 17 + fg) * 17 + fr];
    int cell = ((r >> 4) * 17 + (g >> 4)) * 17 + (b >> 4);
    for (int i = 0; i < 4; i++) {
      uint32_t a = 0;
      for (int k = 0; k < 8; k++)
        if (w[1 + k])
          a += (uint32_t)ink->set->grid[cell + corner[k]][i] * w[1 + k];
      t[i] = (int)(a / w[0]);
    }
  }
  int v[4];
  for (int i = 0; i < 4; i++) {
    int x = t[i] > INK_MAX ? INK_MAX : t[i];
    v[i] = i < 3 ? ink->cmy[x] : ink->k[x];
  }
  int sum = v[0] + v[1] + v[2] + v[3];
  if (sum > ink->set->limit) {
    // K never reaches the limit on its own, so C, M and Y absorb it all.
    int f = (ink->set->limit - v[3]) * 256 / (sum - v[3]);
    for (int i = 0; i < 3; i++)
      v[i] = v[i] * f >> 8;
  }
  for (int i = 0; i < 4; i++)
    out[i] = (int16_t)v[i];
}

void brj_ink_line(const brj_ink_t *ink, brj_ink_use_t use, const uint8_t *rgb,
                  unsigned n, int16_t (*out)[4]) {
  pthread_once(&weights_once, build_weights);
  uint32_t last = UINT32_MAX;
  int16_t v[4] = {0};
  for (unsigned i = 0; i < n; i++, rgb += 3) {
    uint32_t key = (uint32_t)(rgb[0] << 16 | rgb[1] << 8 | rgb[2]);
    if (key != last) {
      last = key;
      int lum = luminance(rgb[0], rgb[1], rgb[2]);
      if (use == BRJ_INK_BLACK)
        v[3] = ink->mono[255 - lum];
      else if (use == BRJ_INK_GREY)
        rgb_to_cmyk(ink, lum, lum, lum, v);
      else
        rgb_to_cmyk(ink, white(rgb[0]), white(rgb[1]), white(rgb[2]), v);
    }
    memcpy(out[i], v, sizeof v);
  }
}
