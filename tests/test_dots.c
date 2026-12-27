// SPDX-License-Identifier: GPL-3.0-or-later
// Pages to dots by Brother's method (libbrj/dots.c). Equality with the Windows
// driver's own output is checked by tests/tools/test_windows_exact.py.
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
  unsigned done;         // rows not in a white band
  uint64_t ink[4];       // ink the dots stand for
  unsigned first, last;  // inked rows
  uint8_t *page;         // plane 0, when set
} out_t;

// Ink of dot sizes 0..4: colour's (black's smallest two differ a little).
static const unsigned dot_ink[16] = {0, 166, 235, 489, 1023};

static const unsigned draft_ink[4] = {0, 322, 499, 1023};

static bool take(void *ctx, const uint8_t *const *planes,
                 const brj_ink_row_t *ink) {
  out_t *o = ctx;
  size_t rb = o->s->row_bytes;
  o->done += ink != NULL;
  bool any = false;
  for (int i = 0; i < 4; i++)
    if (planes[i]) {
      any = true;
      for (size_t b = 0; b < rb; b++)
        for (int at = 0; at < 8; at += (int)o->s->bits)
          o->ink[i] += (o->s->bits == 2 ? draft_ink : dot_ink)
              [planes[i][b] >> at & ((1 << o->s->bits) - 1)];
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

typedef struct {
  unsigned y0, y1, x0, x1;
} box_t;

// A page of colour rgb in the boxes, white elsewhere.
static out_t run_page(brj_dots_t *p, const brj_hbp_settings_t *s,
                      const uint8_t rgb[3], const box_t *box, unsigned boxes,
                      bool turned, uint8_t *dots) {
  out_t o = {.s = s, .first = UINT32_MAX, .page = dots};
  unsigned ch = s->color ? 3 : 1;
  brj_page_t *page = brj_page_new(W, H, 600, ch);
  uint8_t *line = malloc(W * 3);
  for (unsigned y = 0; y < H; y++) {
    memset(line, 255, W * 3);
    for (unsigned i = 0; i < boxes; i++)
      for (unsigned x = box[i].x0; y >= box[i].y0 && y < box[i].y1 && x < box[i].x1; x++)
        memcpy(line + (size_t)x * ch, rgb, ch);
    if (!brj_page_line(page, line))
      abort();
  }
  int x = s->layout.left_px, y = s->layout.top_px, dpi = (int)s->src_dpi;
  brj_page_area(page, x * dpi / 600, y * dpi / 600, s->src_dpi, s->src_width,
                s->src_height);
  const brj_kernel_out_t out = {take, nozzle, &o};
  if (!brj_dots_page(p, page, turned, &out))
    abort();
  brj_page_free(page);
  free(line);
  return o;
}

static brj_hbp_settings_t draft_settings(bool color, const char *sides) {
  brj_hbp_request_t rq = {.color = color, .quality = IPP_QUALITY_DRAFT, .sides = sides};
  brj_hbp_settings_t s;
  char err[256];
  if (!brj_hbp_resolve(brj_model_j470dw(), &rq, &s, err, sizeof err))
    abort();
  return s;
}

static out_t run(const brj_hbp_settings_t *s, const uint8_t rgb[3], unsigned y0,
                 unsigned y1, unsigned x0, unsigned x1, const brj_head_t *head,
                 bool turned, uint8_t *dots) {
  brj_dots_t *p = brj_dots_new(s, head);
  out_t o = run_page(p, s, rgb, &(box_t){y0, y1, x0, x1}, 1, turned, dots);
  brj_dots_free(p);
  return o;
}

TEST(blank_page_has_no_ink) {
  brj_hbp_settings_t s = settings(true);
  static const uint8_t white[3] = {255, 255, 255};
  out_t o = run(&s, white, 0, 0, 0, 0, NULL, false, NULL);
  ASSERT_EQ_INT(o.rows, s.layout.height_px / 2);
  ASSERT_EQ_INT(o.first, UINT32_MAX);
}

TEST(ink_stays_in_place) {
  brj_hbp_settings_t s = settings(true);
  static const uint8_t cyan[3] = {0, 255, 255};
  size_t rb = s.row_bytes;
  uint8_t *page = calloc(s.layout.height_px / 2, rb);
  unsigned top = (unsigned)s.layout.top_px, left = (unsigned)s.layout.left_px;
  out_t o = run(&s, cyan, top + 1000, top + 1400, left + 200, left + 600, NULL,
                false, page);
  ASSERT_EQ_INT(o.rows, s.layout.height_px / 2);
  ASSERT_TRUE(o.first >= 500 && o.first <= 501);
  ASSERT_TRUE(o.last >= 699 && o.last <= 700); // smoothing reaches one row on
  for (unsigned y = 0; y < o.rows; y++)
    for (unsigned x = 0; x < s.width_px; x++)
      if (page[y * rb + x / 2] >> (x & 1 ? 0 : 4) & 15)
        ASSERT_TRUE(x >= 200 && x < 600);
  ASSERT_TRUE(o.ink[0] > 0 && o.ink[2] == 0 && o.ink[3] == 0);
  free(page);

  o = run(&s, cyan, top + 1000, top + 1400, left + 200, left + 600, NULL, true, NULL);
  unsigned h = s.layout.height_px / 2;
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
  ASSERT_EQ_INT(b.asked, b.done); // white bands need no correction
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
  size_t size = s.row_bytes * (s.layout.height_px / 2);
  uint8_t *env = calloc(1, size), *plain = calloc(1, size);
  run(&s, grey, 1000, 1400, 1000, 1400, NULL, false, env);
  s.size.envelope = false;
  run(&s, grey, 1000, 1400, 1000, 1400, NULL, false, plain);
  ASSERT_TRUE(memcmp(env, plain, size) != 0);
  free(env);
  free(plain);
}

// Brother dithers a turned page left to right and mirrors the finished rows,
// padding included: the ink sits mirrored, the row's dots are unturned ones.
TEST(turned_page_mirrors_finished_rows) {
  brj_hbp_settings_t s = settings(true);
  static const uint8_t cyan[3] = {0, 255, 255};
  size_t rb = s.row_bytes;
  unsigned rows = s.layout.height_px / 2, t = (unsigned)s.layout.top_px;
  uint8_t *a = calloc(rows, rb), *b = calloc(rows, rb);
  // Ink symmetric top to bottom: only the columns can tell the two apart.
  run(&s, cyan, t, t + s.layout.height_px, 300, 900, NULL, false, a);
  run(&s, cyan, t, t + s.layout.height_px, 300, 900, NULL, true, b);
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

// Two boxes, more or fewer white bands between them: the same dots.
TEST(white_band_moves_no_state) {
  brj_hbp_settings_t s = settings(true);
  static const uint8_t cyan[3] = {0, 255, 255};
  size_t rb = s.row_bytes, rows = s.layout.height_px / 2, band = s.band_lines;
  uint8_t *dots[2];
  for (unsigned i = 0; i < 2; i++) {
    unsigned at = (unsigned)s.layout.top_px, low = at + (3 + 4 * i) * (unsigned)band;
    const box_t box[2] = {{at + 100, at + 200, 300, 900}, {low + 100, low + 200, 300, 900}};
    brj_dots_t *p = brj_dots_new(&s, NULL);
    dots[i] = calloc(rows, rb);
    out_t o = run_page(p, &s, cyan, box, 2, false, dots[i]);
    ASSERT_EQ_INT(o.done, band); // two bands, two lines a row
    brj_dots_free(p);
  }
  ASSERT_TRUE(memcmp(dots[0] + 3 * band / 2 * rb, dots[1] + 7 * band / 2 * rb,
                     band / 2 * rb) == 0);
  free(dots[0]);
  free(dots[1]);
}

// A blank page between two others leaves no trace; a printed one does.
TEST(blank_page_changes_nothing) {
  brj_hbp_settings_t s = settings(true);
  static const uint8_t cyan[3] = {0, 255, 255};
  const box_t box = {1000, 1100, 300, 900};
  size_t size = s.row_bytes * (s.layout.height_px / 2);
  uint8_t *dots[3];
  for (int i = 0; i < 3; i++) { // before it: nothing, a blank page, a full one
    brj_dots_t *p = brj_dots_new(&s, NULL);
    if (i)
      run_page(p, &s, cyan, &box, i - 1, false, NULL);
    dots[i] = calloc(1, size);
    run_page(p, &s, cyan, &box, 1, false, dots[i]);
    brj_dots_free(p);
  }
  ASSERT_TRUE(memcmp(dots[0], dots[1], size) == 0);
  ASSERT_TRUE(memcmp(dots[0], dots[2], size) != 0);
  for (int i = 0; i < 3; i++)
    free(dots[i]);
}

TEST(ink_save_uses_less_ink) {
  brj_hbp_settings_t s = settings(true);
  static const uint8_t red[3] = {200, 0, 0};
  out_t a = run(&s, red, 1000, 1400, 1000, 1400, NULL, false, NULL);
  s.ink_save = true;
  out_t b = run(&s, red, 1000, 1400, 1000, 1400, NULL, false, NULL);
  ASSERT_TRUE(b.ink[1] > 0 && b.ink[1] < a.ink[1] / 2);
}

TEST(draft_rows) {
  brj_hbp_settings_t s = draft_settings(true, NULL);
  static const uint8_t blue[3] = {0, 0, 255};
  size_t size = (size_t)s.src_height * s.row_bytes;
  uint8_t *up = calloc(1, size), *turned = calloc(1, size);
  out_t o = run(&s, blue, 1200, 1400, 1000, 1400, NULL, false, up);
  ASSERT_EQ_INT(o.rows, s.src_height);
  unsigned top = (1200 - s.layout.top_px) / 2;
  ASSERT_EQ_INT(o.first, top);
  ASSERT_EQ_INT(o.last, top + 99);
  unsigned left = (1000 - s.layout.left_px) / 2;
  size_t outside = 0;
  for (unsigned x = 0; x < s.width_px; x++) {
    unsigned dot = up[(top + 50) * s.row_bytes + x / 4] >> (6 - 2 * (x & 3)) & 3;
    outside += dot && (x < 2 * left || x >= 2 * (left + 200));
  }
  ASSERT_EQ_INT(outside, 0);
  // A turned page: the same place from the other end of padded rows.
  o = run(&s, blue, 1200, 1400, 1000, 1400, NULL, true, turned);
  ASSERT_EQ_INT(o.last, s.src_height - 1 - top);
  const uint8_t *row = turned + (s.src_height - 1 - top - 50) * s.row_bytes;
  size_t in = 0;
  outside = 0;
  unsigned width = (unsigned)s.row_bytes * 4;
  for (unsigned x = 0; x < width; x++) {
    unsigned dot = row[x / 4] >> (6 - 2 * (x & 3)) & 3, at = width - 1 - x;
    bool inside = at >= 2 * left && at < 2 * (left + 200);
    in += dot && inside;
    outside += dot && !inside;
  }
  ASSERT_TRUE(in > 20);
  ASSERT_EQ_INT(outside, 0);
  free(up);
  free(turned);
}

TEST(draft_ignores_droplets) {
  brj_hbp_settings_t s = draft_settings(true, NULL);
  static const uint8_t cyan[3] = {0, 255, 255};
  brj_head_t head;
  memset(&head, 0, sizeof head);
  for (int c = 0; c < 4; c++)
    head.droplet[c] = 1500;
  out_t a = run(&s, cyan, 1000, 1400, 1000, 1400, NULL, false, NULL);
  out_t b = run(&s, cyan, 1000, 1400, 1000, 1400, &head, false, NULL);
  ASSERT_TRUE(a.ink[0] > 0);
  ASSERT_TRUE(a.ink[0] == b.ink[0]);
}

// Photographic: two rows per page line, two dots across per pixel.
TEST(photographic_rows) {
  brj_hbp_settings_t s = settings(true);
  brj_hbp_set_mode(&s, BRJ_MODE_PHOTO);
  static const uint8_t blue[3] = {0, 0, 255};
  size_t size = 2 * (size_t)s.src_height * s.row_bytes;
  uint8_t *up = calloc(1, size);
  out_t o = run(&s, blue, 1200, 1400, 1000, 1400, NULL, false, up);
  ASSERT_EQ_INT(o.rows, 2 * s.src_height);
  unsigned top = 2 * (1200 - s.layout.top_px), left = 2 * (1000 - s.layout.left_px);
  ASSERT_TRUE(o.first >= top && o.first < top + 4);
  ASSERT_TRUE(o.last < top + 400 && o.last >= top + 396);
  size_t in = 0, outside = 0;
  for (unsigned y = 0; y < o.rows; y++)
    for (unsigned x = 0; x < s.width_px; x++) {
      unsigned dot = up[y * s.row_bytes + x / 4] >> (6 - 2 * (x & 3)) & 3;
      bool inside = y >= top && y < top + 400 && x >= left && x < left + 800;
      in += dot && inside;
      outside += dot && !inside;
    }
  ASSERT_TRUE(in > 10000);
  ASSERT_EQ_INT(outside, 0);
  free(up);
}

// The photo kernel applies droplet factors but diffuses with fixed dot weights.
TEST(photo_ignores_nozzle_strength) {
  brj_hbp_settings_t s = settings(true);
  brj_hbp_set_mode(&s, BRJ_MODE_PHOTO);
  static const uint8_t cyan[3] = {0, 255, 255};
  brj_head_t head = {.droplet = {1000, 1000, 1000, 1000}};
  memset(head.ratio, 128, sizeof head.ratio);
  out_t a = run(&s, cyan, 1000, 1200, 1000, 1200, &head, false, NULL);
  memset(head.nozzle[0][1], 160, BRJ_NOZZLES);
  out_t b = run(&s, cyan, 1000, 1200, 1000, 1200, &head, false, NULL);
  ASSERT_TRUE(a.ink[0] > 0);
  ASSERT_EQ_INT(a.ink[0], b.ink[0]);
}

// Glossy paper and transparencies take no black ink: its curve is all zero.
TEST(head_data_on_other_paper) {
  static const char *const types[] = {"photographic-glossy", "photographic-high-gloss",
                                      "transparency", "stationery-inkjet",
                                      "photographic-matte"};
  brj_head_t head;
  memset(&head, 0, sizeof head);
  for (int c = 0; c < 4; c++)
    head.droplet[c] = 750;
  static const uint8_t grey[3] = {90, 90, 90};
  for (size_t i = 0; i < sizeof types / sizeof types[0]; i++) {
    brj_hbp_request_t rq = {.color = true, .media_type = types[i],
                            .quality = IPP_QUALITY_NORMAL};
    brj_hbp_settings_t s;
    char err[256];
    ASSERT_TRUE(brj_hbp_resolve(brj_model_j470dw(), &rq, &s, err, sizeof err));
    out_t a = run(&s, grey, 1000, 1200, 1000, 1200, NULL, false, NULL);
    out_t b = run(&s, grey, 1000, 1200, 1000, 1200, &head, false, NULL);
    ASSERT_TRUE(b.ink[0] > 0 && b.ink[0] < a.ink[0]);
  }
}

TEST(bad_arguments) {
  brj_hbp_settings_t s = settings(true);
  ASSERT_TRUE(brj_dots_new(NULL, NULL) == NULL);
  s.mode = BRJ_MODE_FINE;
  ASSERT_TRUE(brj_dots_new(&s, NULL) == NULL);
}

RUN_TESTS()

// A constant patch crosses the 344-line band boundary at dot row 172.
// Its ordered pattern repeats after 128 dots in both directions.
TEST(dither_tile_wrap) {
  brj_hbp_settings_t s = settings(true);
  s.dither = true;
  static const uint8_t tint[3] = {135, 211, 255};
  size_t rb = s.row_bytes;
  uint8_t *dots = calloc(s.src_height / 2, rb);
  ASSERT_TRUE(dots != NULL);
  run(&s, tint, 121, 901, 195, 700, NULL, false, dots);
  const uint8_t *a = dots + 80 * rb + 72;
  ASSERT_TRUE(memcmp(a, a + 64, 64) == 0);
  ASSERT_TRUE(memcmp(a, a + 128 * rb, 64) == 0);
  ASSERT_TRUE(memcmp(a, a + rb, 64) != 0);
  free(dots);
}
