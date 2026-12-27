// SPDX-License-Identifier: GPL-3.0-or-later
// Colour conversion and resampling (libbrj/color.c, hbp.md §7.6).
#include "brj.h"
#include "color.h"
#include "test.h"

#include <stdlib.h>
#include <string.h>

#define A4 "iso_a4_210x297mm"

static brj_hbp_settings_t settings_for(const char *media, const char *type,
                                       bool color) {
  brj_hbp_request_t rq = {0};
  rq.media = media;
  rq.media_type = type;
  rq.color = color;
  rq.quality = IPP_QUALITY_NORMAL;
  brj_hbp_settings_t s;
  char err[256];
  if (!brj_hbp_resolve(brj_model_j470dw(), &rq, &s, err, sizeof err)) {
    fprintf(stderr, "resolve failed: %s\n", err);
    abort();
  }
  return s;
}

static brj_hbp_settings_t settings(const char *type, bool color) {
  return settings_for(A4, type, color);
}

// Resample tests clear s.type so ink values pass through unlimited and
// pixels can be traced from input to output.

// Collects emitted rows: plane 0 (or the K plane) of each row.
typedef struct {
  unsigned width, np, plane, rows, cap;
  uint8_t *d;
} rows_t;

static bool collect(void *ctx, const uint8_t *const *planes) {
  rows_t *r = ctx;
  if (r->rows == r->cap) {
    r->cap = r->cap ? 2 * r->cap : 64;
    r->d = realloc(r->d, (size_t)r->cap * r->width);
    if (!r->d)
      abort();
  }
  memcpy(r->d + (size_t)r->rows * r->width, planes[r->plane], r->width);
  r->rows++;
  return true;
}

static uint8_t *row_at(rows_t *r, unsigned i) {
  return r->d + (size_t)i * r->width;
}

static rows_t rows_for(const brj_hbp_settings_t *s) {
  rows_t r = {0};
  r.width = s->width_px;
  r.np = s->color ? 4 : 1;
  r.plane = r.np - 1; // K (plain) or the only plane (mono)
  return r;
}

TEST(cmyk_white) {
  brj_hbp_settings_t s = settings("stationery", true);
  uint8_t o[4];
  brj_color_rgb_to_cmyk(&s, 255, 255, 255, o);
  for (int i = 0; i < 4; i++)
    ASSERT_EQ_INT(o[i], 0);
}

TEST(cmyk_black_plain) {
  brj_hbp_settings_t s = settings("stationery", true);
  ASSERT_TRUE(s.use_k);
  uint8_t o[4];
  brj_color_rgb_to_cmyk(&s, 0, 0, 0, o);
  ASSERT_EQ_INT(o[0], 0);
  ASSERT_EQ_INT(o[1], 0);
  ASSERT_EQ_INT(o[2], 0);
  ASSERT_EQ_INT(o[3], 240); // plain K limit 0.940 (hbp.md §7.6)
}

// Plain colour as fitted (docs/calibration/stationery-fit.json).
// Values are the fitted model's output; one count covers 8-bit rounding.
struct patch {
  int r, g, b, c, m, y, k;
};

static void check_patch(const brj_hbp_settings_t *s, const struct patch *p) {
  uint8_t o[4];
  brj_color_rgb_to_cmyk(s, (uint8_t)p->r, (uint8_t)p->g, (uint8_t)p->b, o);
  const int want[4] = {p->c, p->m, p->y, p->k};
  for (int i = 0; i < 4; i++)
    ASSERT_TRUE(abs((int)o[i] - want[i]) <= 1);
}

TEST(cmyk_calibrated_patches) {
  static const struct patch patches[] = {
      {76, 76, 76, 86, 49, 86, 161},    // neutral step
      {128, 128, 128, 54, 41, 67, 29},  // neutral between nodes
      {255, 0, 0, 1, 172, 162, 0},      // red
      {0, 255, 0, 171, 8, 164, 0},      // green
      {0, 0, 255, 178, 136, 2, 0},      // blue
      {255, 255, 0, 1, 0, 178, 0},      // yellow (at its ink limit)
      {0, 255, 255, 178, 4, 0, 0},      // cyan (at its ink limit)
      {255, 0, 255, 3, 178, 5, 0},      // magenta (at its ink limit)
      {76, 0, 0, 16, 143, 94, 130},     // dark red
      {76, 76, 0, 32, 40, 156, 79},     // dark yellow
      {0, 0, 76, 138, 115, 12, 118},    // dark blue
      {76, 0, 76, 35, 163, 37, 147},    // dark magenta
      {200, 80, 40, 10, 128, 152, 10},  // interpolated orange
      {100, 98, 96, 64, 51, 79, 105},   // near-neutral
      {64, 128, 192, 163, 69, 12, 6},   // interpolated blue-grey
  };
  brj_hbp_settings_t s = settings("stationery", true);
  for (size_t i = 0; i < sizeof patches / sizeof patches[0]; i++)
    check_patch(&s, &patches[i]);
}

TEST(cmyk_dark_blue_ramp_starts_at_black) {
  brj_hbp_settings_t s = settings("stationery", true);
  uint8_t black[4], first[4], later[4];
  brj_color_rgb_to_cmyk(&s, 0, 0, 0, black);
  brj_color_rgb_to_cmyk(&s, 0, 0, 1, first);
  brj_color_rgb_to_cmyk(&s, 0, 0, 20, later);
  for (int p = 0; p < 4; p++)
    ASSERT_TRUE(abs((int)first[p] - black[p]) <= 3);
  ASSERT_TRUE(later[0] > first[0]);
  ASSERT_TRUE(later[3] < first[3]);
}

TEST(cmyk_neutral_ramp_monotonic) {
  // From white to black K only increases; composite CMY rises once as the
  // neutral leaves white and falls once as K takes over.
  brj_hbp_settings_t s = settings("stationery", true);
  int changes[4] = {0}, last[4] = {0}, prev[4] = {0};
  bool have = false, saw_ink = false;
  for (int v = 255; v >= 0; v -= 3) {
    uint8_t o[4];
    brj_color_rgb_to_cmyk(&s, (uint8_t)v, (uint8_t)v, (uint8_t)v, o);
    if (v < 250 && v > 20 && o[0] > 0 && o[1] > 0 && o[2] > 0)
      saw_ink = true; // composite, not the naive conversion's K-only midtones
    if (have)
      for (int i = 0; i < 4; i++) {
        int d = (o[i] > prev[i]) - (o[i] < prev[i]);
        if (d && last[i] && d != last[i])
          changes[i]++;
        if (d)
          last[i] = d;
      }
    for (int i = 0; i < 4; i++)
      prev[i] = o[i];
    have = true;
  }
  ASSERT_EQ_INT(changes[3], 0);
  for (int i = 0; i < 3; i++)
    ASSERT_TRUE(changes[i] <= 1);
  ASSERT_TRUE(saw_ink);
}

TEST(cmyk_light_tints_print_without_black) {
  // Pale colours must not vanish, nor carry black specks.
  static const uint8_t tints[][3] = {{230, 230, 230}, {242, 255, 255},
      {255, 242, 242}, {255, 255, 242}, {230, 255, 230}, {255, 230, 210}};
  brj_hbp_settings_t s = settings("stationery", true);
  for (size_t i = 0; i < sizeof tints / sizeof tints[0]; i++) {
    uint8_t o[4];
    brj_color_rgb_to_cmyk(&s, tints[i][0], tints[i][1], tints[i][2], o);
    ASSERT_TRUE(o[0] + o[1] + o[2] >= 3);
    ASSERT_EQ_INT(o[3], 0);
  }
}

TEST(cmyk_black_hq) {
  // Composite black on glossy: each plane under its limit, and the sum
  // capped at Brother's pure-black total (1.048 of one full ink).
  brj_hbp_settings_t s = settings("photographic-glossy", true);
  ASSERT_TRUE(!s.use_k);
  uint8_t o[4];
  brj_color_rgb_to_cmyk(&s, 0, 0, 0, o);
  ASSERT_TRUE(o[0] > 0 && o[0] <= 112); // C limit 0.438
  ASSERT_TRUE(o[1] > 0 && o[1] <= 128); // M limit 0.500
  ASSERT_TRUE(o[2] > 0 && o[2] <= 128); // Y limit 0.500
  ASSERT_EQ_INT(o[3], 0);
  int sum = o[0] + o[1] + o[2];
  ASSERT_TRUE(sum >= 264 && sum <= 270); // 1.048 x 255 = 267.2
}

TEST(cmyk_ink_limit_plain) {
  // Solid cyan on plain paper sits at the 0.70 media limit (hbp.md §7.6),
  // with the trace of magenta the printer's own cyan needs.
  brj_hbp_settings_t s = settings("stationery", true);
  uint8_t o[4];
  brj_color_rgb_to_cmyk(&s, 0, 255, 255, o);
  ASSERT_TRUE(abs((int)o[0] - 178) <= 1);
  ASSERT_TRUE(o[1] <= 5);
  ASSERT_EQ_INT(o[2], 0);
  ASSERT_EQ_INT(o[3], 0);
}

TEST(cmyk_ink_limit_every_type) {
  // Every media type limits every plane below full ink.
  const brj_model_t *m = brj_model_j470dw();
  for (size_t i = 0; i < m->num_media_types; i++) {
    brj_hbp_settings_t s = settings(m->media_types[i].pwg, true);
    uint8_t o[4];
    brj_color_rgb_to_cmyk(&s, 0, 255, 255, o);
    ASSERT_TRUE(o[0] > 0 && o[0] < 180);
    brj_color_rgb_to_cmyk(&s, 255, 0, 255, o);
    ASSERT_TRUE(o[1] > 0 && o[1] < 180);
    brj_color_rgb_to_cmyk(&s, 255, 255, 0, o);
    ASSERT_TRUE(o[2] > 0 && o[2] < 180);
  }
}

TEST(cmyk_ink_scale) {
  brj_hbp_settings_t s = settings("stationery", true);
  uint8_t o[4];
  brj_color_rgb_to_cmyk(&s, 255, 0, 0, o);
  ASSERT_TRUE(abs((int)o[1] - 172) <= 1);
  ASSERT_TRUE(abs((int)o[2] - 162) <= 1);
  s.ink_scale = 0.8f; // draft
  brj_color_rgb_to_cmyk(&s, 255, 0, 0, o);
  ASSERT_TRUE(abs((int)o[1] - 138) <= 1);
  ASSERT_TRUE(abs((int)o[2] - 130) <= 1);
  s.ink_scale = 0.7f; // ink-save
  brj_color_rgb_to_cmyk(&s, 255, 0, 0, o);
  ASSERT_TRUE(abs((int)o[1] - 120) <= 1);
  ASSERT_TRUE(abs((int)o[2] - 113) <= 1);
}

TEST(cmyk_grid_caps) {
  // Every sRGB lattice point stays inside the media's per-plane and total
  // limits, allowing for final 8-bit rounding.
  brj_hbp_settings_t s = settings("stationery", true);
  for (int r = 0; r < 256; r += 17)
    for (int g = 0; g < 256; g += 17)
      for (int b = 0; b < 256; b += 17) {
        uint8_t o[4];
        brj_color_rgb_to_cmyk(&s, (uint8_t)r, (uint8_t)g, (uint8_t)b, o);
        int sum = 0;
        for (int i = 0; i < 4; i++) {
          ASSERT_TRUE(o[i] <= (int)(255.0f * s.type->ink_max[i] + 1.5f));
          sum += o[i];
        }
        ASSERT_TRUE(sum <= (int)(255.0f * s.type->ink_total + 2.0f));
      }
}

TEST(cmyk_mono_luma) {
  brj_hbp_settings_t s = settings("stationery", false);
  uint8_t o[4];
  brj_color_rgb_to_cmyk(&s, 0, 0, 0, o);
  ASSERT_EQ_INT(o[3], 240);
  brj_color_rgb_to_cmyk(&s, 255, 255, 255, o);
  ASSERT_EQ_INT(o[3], 0);
  ASSERT_EQ_INT(o[0], 0);
}

// 300-dpi gray input on plain A4: one device row per line, and device pixel
// i shows the input pixel under 600-dpi page column left_px + i.
TEST(resample_300_plain) {
  brj_hbp_settings_t s = settings("stationery", false);
  s.type = NULL; // geometry only: no ink limits
  unsigned w = 2480, h = 3508;
  brj_color_t *c = brj_color_new(&s, w, h, 300, 1);
  ASSERT_TRUE(c != NULL);
  uint8_t *line = malloc(w);
  for (unsigned x = 0; x < w; x++)
    line[x] = (uint8_t)(255 - (x & 0x7F));
  rows_t r = rows_for(&s);
  for (unsigned y = 0; y < 200; y++)
    ASSERT_TRUE(brj_color_line(c, line, collect, &r));
  ASSERT_TRUE(brj_color_flush(c, collect, &r));
  // Lines 0..33 lie above the imageable area (top_px 68 at 600 dpi).
  ASSERT_EQ_INT(r.rows, 200 - s.layout->top_px / 2);
  for (unsigned i = 0; i < s.width_px; i++) {
    unsigned src = (s.layout->left_px + i) / 2;
    ASSERT_EQ_INT(row_at(&r, 5)[i], src & 0x7F);
  }
  // Each input pixel twice across.
  ASSERT_EQ_INT(row_at(&r, 0)[0], row_at(&r, 0)[1]);
  ASSERT_EQ_INT(row_at(&r, 0)[2], row_at(&r, 0)[3]);
  brj_color_free(c);
  free(line);
  free(r.d);
}

TEST(resample_600_plain_average) {
  brj_hbp_settings_t s = settings("stationery", false);
  s.type = NULL; // geometry only: no ink limits
  unsigned w = 4960, h = 7016;
  brj_color_t *c = brj_color_new(&s, w, h, 600, 1);
  ASSERT_TRUE(c != NULL);
  uint8_t *white = malloc(w), *black = malloc(w);
  memset(white, 255, w);
  memset(black, 0, w);
  rows_t r = rows_for(&s);
  // top_px 68: device row 0 averages input lines 68 and 69.
  for (unsigned y = 0; y < 68; y++)
    ASSERT_TRUE(brj_color_line(c, white, collect, &r));
  ASSERT_EQ_INT(r.rows, 0);
  ASSERT_TRUE(brj_color_line(c, white, collect, &r)); // ink 0
  ASSERT_EQ_INT(r.rows, 0);
  ASSERT_TRUE(brj_color_line(c, black, collect, &r)); // ink 255
  ASSERT_EQ_INT(r.rows, 1);
  ASSERT_TRUE(row_at(&r, 0)[0] >= 127 && row_at(&r, 0)[0] <= 129);
  ASSERT_TRUE(row_at(&r, 0)[s.width_px - 1] >= 127 &&
              row_at(&r, 0)[s.width_px - 1] <= 129);
  brj_color_free(c);
  free(white);
  free(black);
  free(r.d);
}

TEST(resample_600_hq_rows) {
  brj_hbp_settings_t s = settings("photographic-glossy", true);
  s.type = NULL; // geometry only: no ink limits
  ASSERT_EQ_INT(s.y_dpi, 1200);
  unsigned w = 4960, h = 7016;
  brj_color_t *c = brj_color_new(&s, w, h, 600, 3);
  ASSERT_TRUE(c != NULL);
  uint8_t *line = calloc(w, 3); // black
  rows_t r = rows_for(&s);
  r.plane = 0; // C
  for (unsigned y = 0; y < (unsigned)s.layout->top_px; y++)
    ASSERT_TRUE(brj_color_line(c, line, collect, &r));
  ASSERT_EQ_INT(r.rows, 0);
  ASSERT_TRUE(brj_color_line(c, line, collect, &r));
  ASSERT_EQ_INT(r.rows, 2);
  ASSERT_EQ_INT(row_at(&r, 1)[0], 255);
  ASSERT_EQ_INT(row_at(&r, 1)[s.width_px - 1], 255);
  brj_color_free(c);
  free(line);
  free(r.d);
}

// Gray input in HQ (mono) is composite C = M = Y, with an empty K.
TEST(resample_hq_mono_composite) {
  brj_hbp_settings_t s = settings("photographic-glossy", false);
  s.type = NULL; // geometry only: no ink limits
  unsigned w = 2480, h = 3508;
  brj_color_t *c = brj_color_new(&s, w, h, 300, 1);
  ASSERT_TRUE(c != NULL);
  uint8_t *line = malloc(w);
  memset(line, 100, w);
  rows_t rc = rows_for(&s), rk = rows_for(&s);
  rc.plane = 1;
  rk.plane = 3;
  for (unsigned y = 0; y < 40; y++) {
    ASSERT_TRUE(brj_color_line(c, line, collect, &rc));
  }
  brj_color_free(c);
  c = brj_color_new(&s, w, h, 300, 1);
  for (unsigned y = 0; y < 40; y++)
    ASSERT_TRUE(brj_color_line(c, line, collect, &rk));
  ASSERT_TRUE(rc.rows > 0);
  ASSERT_EQ_INT(row_at(&rc, 0)[10], 155);
  ASSERT_EQ_INT(row_at(&rk, 0)[10], 0);
  brj_color_free(c);
  free(line);
  free(rc.d);
  free(rk.d);
}

TEST(resample_odd_width) {
  brj_hbp_settings_t s = settings("stationery", true);
  s.type = NULL; // geometry only: no ink limits
  unsigned w = 4961, h = 200;
  brj_color_t *c = brj_color_new(&s, w, h, 600, 3);
  ASSERT_TRUE(c != NULL);
  uint8_t *line = calloc(w, 3);
  rows_t r = rows_for(&s);
  for (unsigned y = 0; y < h; y++)
    ASSERT_TRUE(brj_color_line(c, line, collect, &r));
  ASSERT_TRUE(brj_color_flush(c, collect, &r));
  ASSERT_EQ_INT(r.width, s.width_px);
  ASSERT_TRUE(r.rows > 0);
  ASSERT_EQ_INT(row_at(&r, 0)[s.width_px - 1], 255);
  brj_color_free(c);
  free(line);
  free(r.d);
}

TEST(resample_crop_oversize) {
  brj_hbp_settings_t s = settings("stationery", true);
  s.type = NULL; // geometry only: no ink limits
  unsigned w = 6000, h = 9000;
  brj_color_t *c = brj_color_new(&s, w, h, 600, 3);
  ASSERT_TRUE(c != NULL);
  uint8_t *line = calloc(w, 3);
  rows_t r = rows_for(&s);
  for (unsigned y = 0; y < h; y++)
    ASSERT_TRUE(brj_color_line(c, line, collect, &r));
  ASSERT_TRUE(brj_color_flush(c, collect, &r));
  ASSERT_TRUE(r.rows <= s.layout->height_px * s.y_dpi / 600);
  ASSERT_TRUE(r.rows > 0);
  brj_color_free(c);
  free(line);
  free(r.d);
}

// A 600-dpi plain page whose last line pairs with nothing: flush emits the
// half row with the missing line as 0 ink.
TEST(resample_flush_half_row) {
  brj_hbp_settings_t s = settings("stationery", false);
  s.type = NULL; // geometry only: no ink limits
  unsigned w = 4960, h = 71;
  brj_color_t *c = brj_color_new(&s, w, h, 600, 1);
  uint8_t *black = calloc(w, 1);
  rows_t r = rows_for(&s);
  for (unsigned y = 0; y < h; y++)
    ASSERT_TRUE(brj_color_line(c, black, collect, &r));
  ASSERT_EQ_INT(r.rows, 1); // lines 68,69
  ASSERT_TRUE(brj_color_flush(c, collect, &r));
  ASSERT_EQ_INT(r.rows, 2); // line 70 + nothing
  ASSERT_TRUE(row_at(&r, 1)[0] >= 127 && row_at(&r, 1)[0] <= 128);
  ASSERT_TRUE(brj_color_flush(c, collect, &r));
  ASSERT_EQ_INT(r.rows, 2);
  brj_color_free(c);
  free(black);
  free(r.d);
}

// Borderless: the area is larger than a page of the paper's size, which lies
// in its middle.
TEST(resample_borderless_paper_size) {
  brj_hbp_request_t rq = {.media = A4, .media_type = "stationery", .borderless = true,
                          .quality = IPP_QUALITY_NORMAL};
  brj_hbp_settings_t s;
  char err[256];
  ASSERT_TRUE(brj_hbp_resolve(brj_model_j470dw(), &rq, &s, err, sizeof err));
  s.type = NULL; // geometry only: no ink limits
  unsigned w = 4960, h = 7016;
  brj_color_t *c = brj_color_new(&s, w, h, 600, 1);
  uint8_t *black = calloc(w, 1);
  rows_t r = rows_for(&s);
  for (unsigned y = 0; y < h; y++)
    ASSERT_TRUE(brj_color_line(c, black, collect, &r));
  ASSERT_TRUE(r.rows >= 31 + h / 2);
  ASSERT_EQ_INT(row_at(&r, 30)[1000], 0); // above the paper
  ASSERT_EQ_INT(row_at(&r, 31)[1000], 255);
  ASSERT_EQ_INT(row_at(&r, 31)[61], 0);
  ASSERT_EQ_INT(row_at(&r, 31)[62], 255);
  brj_color_free(c);
  free(black);
  free(r.d);
}

TEST(color_bad_args) {
  brj_hbp_settings_t s = settings("stationery", true);
  ASSERT_TRUE(brj_color_new(&s, 100, 100, 450, 3) == NULL);
  ASSERT_TRUE(brj_color_new(&s, 100, 100, 600, 2) == NULL);
  ASSERT_TRUE(brj_color_new(&s, 0, 100, 600, 3) == NULL);
}

RUN_TESTS()
