// SPDX-License-Identifier: GPL-3.0-or-later
// Windows-exact plain paper (libbrj/plain.c). Dot-for-dot equality with
// Brother's own output is checked by tests/tools/test_plain_exact.py.
#include "brj.h"
#include "test.h"

#include <stdlib.h>

#define W 4960u
#define H 7016u

static brj_hbp_settings_t settings_for(bool color, const char *media,
                                       const char *sides) {
  brj_hbp_request_t rq = {.color = color, .quality = IPP_QUALITY_NORMAL,
                          .media = media, .sides = sides};
  brj_hbp_settings_t s;
  char err[256];
  if (!brj_hbp_resolve(brj_model_j470dw(), &rq, &s, err, sizeof err))
    abort();
  return s;
}

static brj_hbp_settings_t settings(bool color) {
  return settings_for(color, NULL, NULL);
}

typedef struct {
  const brj_hbp_settings_t *s;
  unsigned rows, asked;
  uint64_t ink[4];       // ink the dots stand for
  unsigned first, last;  // inked rows
  uint8_t *page;         // plane 0, when set
} out_t;

// Ink of dot sizes 0..4: colour's (black's smallest two differ a little).
static const unsigned dot_ink[16] = {0, 166, 235, 489, 1023};

static bool take(void *ctx, const uint8_t *const *planes) {
  out_t *o = ctx;
  size_t rb = o->s->width_px / 2;
  bool any = false;
  for (int i = 0; i < 4; i++)
    if (planes[i]) {
      any = true;
      for (size_t b = 0; b < rb; b++)
        o->ink[i] += dot_ink[planes[i][b] >> 4] + dot_ink[planes[i][b] & 15];
    }
  if (o->page && planes[0])
    memcpy(o->page + o->rows * rb, planes[0], rb);
  if (any) {
    if (!o->ink[0] && !o->ink[1] && !o->ink[2] && !o->ink[3])
      abort();
    if (o->first == UINT32_MAX)
      o->first = o->rows;
    o->last = o->rows;
  }
  o->rows++;
  return true;
}

static unsigned nozzle(void *ctx) {
  out_t *o = ctx;
  o->asked++;
  return o->rows % 209 + 1;
}

// A page of colour (r, g, b) on lines [y0, y1), pixels [x0, x1).
static out_t run(const brj_hbp_settings_t *s, const uint8_t rgb[3], unsigned y0,
                 unsigned y1, unsigned x0, unsigned x1, const brj_head_t *head,
                 bool rotate, uint8_t *page) {
  out_t o = {.s = s, .first = UINT32_MAX, .page = page};
  unsigned ch = s->color ? 3 : 1;
  brj_plain_t *p = brj_plain_new(s, W, H, 600, ch, head, rotate);
  uint8_t *white = malloc(W * 3), *line = malloc(W * 3);
  memset(white, 255, W * 3);
  memset(line, 255, W * 3);
  for (unsigned x = x0; x < x1; x++)
    memcpy(line + (size_t)x * ch, rgb, ch);
  for (unsigned y = 0; y < H; y++)
    if (!brj_plain_line(p, y >= y0 && y < y1 ? line : white))
      abort();
  if (!brj_plain_finish(p, take, nozzle, &o))
    abort();
  brj_plain_free(p);
  free(white);
  free(line);
  return o;
}

TEST(colours) {
  int16_t v[4];
  brj_plain_rgb_to_cmyk(255, 255, 255, v);
  for (int i = 0; i < 4; i++)
    ASSERT_EQ_INT(v[i], 0);
  brj_plain_rgb_to_cmyk(254, 254, 254, v); // Brother prints 254 as white
  for (int i = 0; i < 4; i++)
    ASSERT_EQ_INT(v[i], 0);
  brj_plain_rgb_to_cmyk(0, 0, 0, v);
  ASSERT_TRUE(v[3] > 850);
  for (int r = 0; r < 256; r += 15)
    for (int g = 0; g < 256; g += 15)
      for (int b = 0; b < 256; b += 15) {
        brj_plain_rgb_to_cmyk((uint8_t)r, (uint8_t)g, (uint8_t)b, v);
        int sum = 0;
        for (int i = 0; i < 4; i++) {
          ASSERT_TRUE(v[i] >= 0 && v[i] <= 1023);
          sum += v[i];
        }
        ASSERT_TRUE(sum <= 1148);
      }
}

TEST(blank_page_has_no_ink) {
  brj_hbp_settings_t s = settings(true);
  static const uint8_t white[3] = {255, 255, 255};
  out_t o = run(&s, white, 0, 0, 0, 0, NULL, false, NULL);
  ASSERT_EQ_INT(o.rows, s.layout->height_px / 2);
  ASSERT_EQ_INT(o.first, UINT32_MAX);
}

TEST(ink_stays_in_place) {
  brj_hbp_settings_t s = settings(true);
  static const uint8_t cyan[3] = {0, 255, 255};
  size_t rb = s.width_px / 2;
  uint8_t *page = calloc(s.layout->height_px / 2, rb);
  unsigned top = s.layout->top_px, left = s.layout->left_px;
  out_t o = run(&s, cyan, top + 1000, top + 1400, left + 200, left + 600, NULL,
                false, page);
  ASSERT_EQ_INT(o.rows, s.layout->height_px / 2);
  ASSERT_TRUE(o.first >= 500 && o.first <= 501);
  ASSERT_TRUE(o.last >= 699 && o.last <= 700); // smoothing reaches one row on
  for (unsigned y = 0; y < o.rows; y++)
    for (unsigned x = 0; x < s.width_px; x++)
      if (page[y * rb + x / 2] >> (x & 1 ? 0 : 4) & 15)
        ASSERT_TRUE(x >= 200 && x < 600);
  ASSERT_TRUE(o.ink[0] > 0 && o.ink[2] == 0 && o.ink[3] == 0);
  free(page);

  o = run(&s, cyan, top + 1000, top + 1400, left + 200, left + 600, NULL, true, NULL);
  unsigned h = s.layout->height_px / 2;
  ASSERT_TRUE(o.first >= h - 700 && o.first <= h - 699);
}

TEST(mono_is_black_only) {
  brj_hbp_settings_t s = settings(false);
  static const uint8_t grey[3] = {128};
  out_t o = run(&s, grey, 1000, 1400, 1000, 1400, NULL, false, NULL);
  ASSERT_TRUE(o.ink[0] > 0); // the only plane
  ASSERT_EQ_INT(o.ink[1] + o.ink[2] + o.ink[3], 0);
}

TEST(head_data_changes_ink) {
  brj_hbp_settings_t s = settings(true);
  static const uint8_t cyan[3] = {0, 255, 255};
  brj_head_t h = {.droplet = {1000, 1100, 1000, 1000}};
  out_t a = run(&s, cyan, 1000, 1800, 1000, 1800, NULL, false, NULL);
  out_t b = run(&s, cyan, 1000, 1800, 1000, 1800, &h, false, NULL);
  ASSERT_EQ_INT(b.asked, s.layout->height_px / 2);
  double more = (double)b.ink[0] / (double)a.ink[0];
  ASSERT_TRUE(more > 1.05 && more < 1.15);
  // Strong nozzles place less: every cyan nozzle at +64/1023.
  h.droplet[1] = 1000;
  memset(h.ratio, 0x80, sizeof h.ratio);
  memset(h.nozzle[0][1], 64, sizeof h.nozzle[0][1]);
  out_t c = run(&s, cyan, 1000, 1800, 1000, 1800, &h, false, NULL);
  double less = (double)c.ink[0] / (double)a.ink[0];
  ASSERT_TRUE(less > 0.90 && less < 0.97);
}

// Two-sided pages have tables of their own, with a lower ink limit.
TEST(two_sided_uses_less_ink) {
  brj_hbp_settings_t one = settings(true);
  brj_hbp_settings_t two = settings_for(true, NULL, "two-sided-short-edge");
  static const uint8_t black[3] = {0, 0, 0};
  out_t a = run(&one, black, 1000, 1400, 1000, 1400, NULL, false, NULL);
  out_t b = run(&two, black, 1000, 1400, 1000, 1400, NULL, false, NULL);
  ASSERT_TRUE(b.ink[3] > 0 && b.ink[3] < a.ink[3]);
}

// Brother mixes two-sided greys from all four inks.
TEST(two_sided_grey_is_composite) {
  brj_hbp_settings_t s = settings_for(false, NULL, "two-sided-long-edge");
  ASSERT_TRUE(s.color && s.grey);
  ASSERT_EQ_INT(s.I, 0x41);
  static const uint8_t grey[3] = {128, 128, 128};
  out_t o = run(&s, grey, 1000, 1400, 1000, 1400, NULL, false, NULL);
  for (int i = 0; i < 4; i++)
    ASSERT_TRUE(o.ink[i] > 0);
}

// Envelopes have black levels of their own: the same black, other dots.
TEST(envelope_black_levels) {
  brj_hbp_settings_t s = settings_for(false, "iso_c5_162x229mm", NULL);
  static const uint8_t grey[3] = {128, 128, 128};
  size_t size = (size_t)s.width_px / 2 * (s.layout->height_px / 2);
  uint8_t *env = calloc(1, size), *plain = calloc(1, size);
  run(&s, grey, 1000, 1400, 1000, 1400, NULL, false, env);
  brj_media_size_t sheet = *s.size;
  sheet.envelope = false;
  s.size = &sheet;
  run(&s, grey, 1000, 1400, 1000, 1400, NULL, false, plain);
  ASSERT_TRUE(memcmp(env, plain, size) != 0);
  free(env);
  free(plain);
}

// Brother dithers a turned page left to right and mirrors the finished rows,
// so the ink sits mirrored but the row's dots are those of the unturned page.
TEST(turned_page_mirrors_finished_rows) {
  brj_hbp_settings_t s = settings(true);
  static const uint8_t cyan[3] = {0, 255, 255};
  size_t rb = s.width_px / 2;
  unsigned rows = s.layout->height_px / 2, t = s.layout->top_px;
  uint8_t *a = calloc(rows, rb), *b = calloc(rows, rb);
  // Ink symmetric top to bottom: only the columns can tell the two apart.
  run(&s, cyan, t, t + s.layout->height_px, 300, 900, NULL, false, a);
  run(&s, cyan, t, t + s.layout->height_px, 300, 900, NULL, true, b);
  bool same = true;
  for (size_t y = 0; y < rows; y++)
    for (size_t i = 0; i < rb; i++) {
      uint8_t v = b[y * rb + rb - 1 - i];
      same = same && a[y * rb + i] == (uint8_t)(v >> 4 | v << 4);
    }
  ASSERT_TRUE(same);
  free(a);
  free(b);
}

TEST(draft_uses_less_ink) {
  brj_hbp_settings_t s = settings(true);
  static const uint8_t red[3] = {255, 0, 0};
  out_t a = run(&s, red, 1000, 1400, 1000, 1400, NULL, false, NULL);
  s.ink_scale = 0.8f;
  out_t b = run(&s, red, 1000, 1400, 1000, 1400, NULL, false, NULL);
  double r = (double)b.ink[1] / (double)a.ink[1];
  ASSERT_TRUE(r > 0.75 && r < 0.85);
}

TEST(bad_arguments) {
  brj_hbp_settings_t s = settings(true);
  ASSERT_TRUE(brj_plain_new(&s, W, H, 450, 3, NULL, false) == NULL);
  ASSERT_TRUE(brj_plain_new(&s, W, H, 600, 2, NULL, false) == NULL);
  ASSERT_TRUE(brj_plain_new(&s, 0, H, 600, 3, NULL, false) == NULL);
  s.mode = BRJ_HBP_HQ;
  ASSERT_TRUE(brj_plain_new(&s, W, H, 600, 3, NULL, false) == NULL);
}

RUN_TESTS()
