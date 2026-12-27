// SPDX-License-Identifier: GPL-3.0-or-later
// HBP stream writer (hbp.md §4, §7). That its passes are the Windows driver's
// is for tests/test_hbp_replay.c and tests/tools/test_windows_exact.py.
#include "brj.h"
#include "hbp_compress.h"
#include "hbp_decode.h"
#include "hbp_writer.h"
#include "test.h"

#include <stdlib.h>

#define A4 "iso_a4_210x297mm"

// --- helpers ---------------------------------------------------------------

typedef struct {
  uint8_t *d;
  size_t n, cap;
  size_t fail_after; // 0 = never fail; else fail once n would exceed this
} membuf_t;

static bool mem_write(void *ctx, const void *buf, size_t len) {
  membuf_t *m = ctx;
  if (m->fail_after && m->n + len > m->fail_after)
    return false;
  if (m->n + len > m->cap) {
    size_t nc = m->cap ? m->cap : 65536;
    while (nc < m->n + len)
      nc *= 2;
    m->d = realloc(m->d, nc);
    if (!m->d)
      abort();
    m->cap = nc;
  }
  memcpy(m->d + m->n, buf, len);
  m->n += len;
  return true;
}

static brj_hbp_settings_t settings(const char *media, const char *type,
                                   bool color, bool borderless) {
  brj_hbp_request_t rq = {0};
  rq.media = media;
  rq.media_type = type;
  rq.color = color;
  rq.quality = IPP_QUALITY_NORMAL;
  rq.borderless = borderless;
  brj_hbp_settings_t s;
  char err[256];
  if (!brj_hbp_resolve(brj_model_j470dw(), &rq, &s, err, sizeof err)) {
    fprintf(stderr, "resolve failed: %s\n", err);
    abort();
  }
  return s;
}

// Row k of plane i in a test page; no two rows alike.
static void pattern(uint8_t *buf, const brj_hbp_settings_t *s, unsigned k,
                    unsigned i) {
  uint32_t v = (k * 4 + i + 1) * 2654435761u;
  for (size_t b = 0; b < s->row_bytes; b++) {
    v = v * 1664525 + 1013904223;
    buf[b] = b % 16 < 12 ? (uint8_t)(v >> 24) : 0; // runs and literals
  }
}

typedef struct {
  unsigned from, to; // inked rows; the page has `rows` rows
  unsigned rows;
  int ink;           // C, M and Y ink told to the direction rule; -1: none
  bool cmy;          // no K
} spec_t;

static bool write_rows(brj_hbp_writer_t *w, const brj_hbp_settings_t *s,
                       const spec_t *p) {
  unsigned np = s->color ? 4 : 1;
  uint8_t *buf[4];
  int16_t *cmyk = calloc(s->src_width, 4 * sizeof *cmyk);
  for (unsigned x = 0; x < s->src_width && p->ink > 0; x++)
    cmyk[4 * x] = cmyk[4 * x + 1] = cmyk[4 * x + 2] = (int16_t)p->ink;
  const brj_ink_row_t ink = {cmyk, 0, s->src_width, false};
  for (unsigned i = 0; i < 4; i++)
    buf[i] = malloc(s->row_bytes);
  bool ok = true;
  for (unsigned k = 0; k < p->rows && ok; k++) {
    const uint8_t *planes[4] = {0};
    bool any = k >= p->from && k < p->to;
    for (unsigned i = 0; any && i < np; i++)
      if (!(p->cmy && i == 3)) {
        pattern(buf[i], s, k, i);
        planes[i] = buf[i];
      }
    ok = brj_hbp_writer_row(w, any ? planes : NULL, p->ink >= 0 ? &ink : NULL);
  }
  for (unsigned i = 0; i < 4; i++)
    free(buf[i]);
  free(cmyk);
  return ok;
}

// A one-page job; NULL p: a page without rows.
static bool run_job(const brj_hbp_settings_t *s, const spec_t *p, int side,
                    bool turned, membuf_t *m, brj_hbp_page_info_t *info,
                    hbpd_job_t *j) {
  brj_hbp_writer_t *w = brj_hbp_writer_new(s, mem_write, m);
  if (!w)
    return false;
  bool ok = brj_hbp_write_prologue(mem_write, m, false) &&
            brj_hbp_writer_page_begin(w, side, turned) &&
            (!p || write_rows(w, s, p)) && brj_hbp_writer_page_end(w, info) &&
            mem_write(m, "\f", 1) && brj_hbp_write_epilogue(mem_write, m);
  brj_hbp_writer_free(w);
  if (ok && !hbpd_parse(m->d, m->n, j)) {
    fprintf(stderr, "  parse: %s\n", j->error);
    return false;
  }
  return ok;
}

// Every dot of the page is printed exactly once, at its row's place: row k
// covers `split` lines of `unit` from the first one on. NULL, or what is wrong.
static const char *check_dots(const brj_hbp_settings_t *s, const hbpd_page_t *pg,
                              const spec_t *p) {
  const brj_pass_layout_t *l = s->passes;
  unsigned np = s->color ? 4 : 1, pos = 0;
  size_t rb = s->row_bytes;
  uint8_t *got = calloc((size_t)p->rows * np, rb), *row = malloc(rb);
  const char *bad = NULL;
  for (size_t q = 0; q < pg->num_passes && !bad; q++) {
    const hbpd_pass_t *ps = &pg->passes[q];
    pos += ps->feed_before;
    for (unsigned i = 0; i < ps->slots && !bad; i++) {
      if (!ps->rows[i])
        continue;
      long y = (long)(pos + 80 * (i / np)) - (long)l->top;
      long k = y / (long)(l->unit * l->split);
      if (y < 0 || y % l->unit || k >= (long)p->rows) {
        bad = "a row off the page";
        break;
      }
      memset(row, 0, rb);
      if (hbpd_unpack_row(ps->rows[i], ps->row_len[i], row, rb) == SIZE_MAX)
        bad = "a bad row";
      uint8_t *d = got + ((size_t)k * np + i % np) * rb;
      for (size_t b = 0; b < rb; b++) {
        if (d[b] & row[b])
          bad = "a dot printed twice";
        d[b] |= row[b];
      }
    }
  }
  for (unsigned k = 0; k < p->rows && !bad; k++)
    for (unsigned i = 0; i < np && !bad; i++) {
      memset(row, 0, rb);
      if (k >= p->from && k < p->to && !(p->cmy && i == 3))
        pattern(row, s, k, i);
      if (memcmp(row, got + ((size_t)k * np + i) * rb, rb))
        bad = "dots missing or wrong";
    }
  free(got);
  free(row);
  return bad;
}

static unsigned data_rows(const brj_hbp_settings_t *s) {
  return s->src_height * s->y_dpi / s->src_dpi;
}

// --- tests -----------------------------------------------------------------

// Byte-exact page 1 header of a two-sided job, and the job's frame.
TEST(header_and_frame) {
  brj_hbp_settings_t s = settings(A4, "stationery", true, false);
  membuf_t m = {0};
  hbpd_job_t j;
  ASSERT_TRUE(run_job(&s, NULL, 1, false, &m, NULL, &j));
  static const uint8_t want[] = {
      0x1b, 0x7c, 0x01, 0x00, 0x0c, 0x1b, 0x40, 0x1b, 0x7c, 0x01, 0x00, 0x0c,
      'R',  0x02, 0x01, 'I',  0x41, 'M',  0x08, 'D',  0x00, 'N',  0x04, 0x00,
      'N',  0x05, 0x00, 'P',  0x80, 0x01, 0xd1, 'T',  0x01, 's',  0x01, 'S',
      0x44, 0x00, 0x44, 0x00, 0x44, 0x00, 0x48, 0x00, '2',  'S',  0x00, '2',
      'R',  0x01, 'y',  0x00, 'U',  'S',  0x04, 0x00, 0x02, 0x01, 0x00, 0x51,
      'Y',  0x00, 0x00, 'X',  0x00, 0x00, 'I',  0x41};
  ASSERT_TRUE(m.n > 4608 + sizeof want);
  for (size_t i = 0; i < 4608; i++)
    if (m.d[i])
      TEST_FAIL_("byte %zu is not NUL", i);
  for (size_t i = 0; i < sizeof want; i++)
    if (m.d[4608 + i] != want[i])
      TEST_FAIL_("header byte %zu: %02x, want %02x", i, m.d[4608 + i], want[i]);
  static const uint8_t tail[] = {0x0C, 0x1B, 0x40};
  ASSERT_TRUE(memcmp(m.d + m.n - 3, tail, 3) == 0);
  hbpd_free(&j);
  free(m.d);
}

// A turned page swaps the top and bottom margins; the padding of its rows
// (4 pixels on A4) moves to the left, out of the third margin.
TEST(turned_page_margins) {
  brj_hbp_settings_t s = settings(A4, "stationery", true, false);
  brj_hbp_set_mode(&s, BRJ_MODE_DRAFT);
  for (int draft = 1; draft >= 0; draft--) {
    membuf_t m = {0};
    hbpd_job_t j;
    ASSERT_TRUE(run_job(&s, NULL, 2, true, &m, NULL, &j));
    const hbpd_header_t *h = &j.pages[0].h;
    ASSERT_EQ_INT(h->S[0], s.layout.S[1]);
    ASSERT_EQ_INT(h->S[1], s.layout.S[0]);
    ASSERT_EQ_INT(h->S[2], draft ? 56 : 64);
    ASSERT_EQ_INT(h->S[3], 72);
    ASSERT_EQ_INT(h->dup_side, 2);
    hbpd_free(&j);
    free(m.d);
    brj_hbp_set_mode(&s, BRJ_MODE_NORMAL);
  }
}

TEST(blank_page) {
  brj_hbp_settings_t s = settings(A4, "stationery", true, false);
  membuf_t m = {0};
  hbpd_job_t j;
  brj_hbp_page_info_t info;
  ASSERT_TRUE(run_job(&s, NULL, 0, false, &m, &info, &j));
  ASSERT_EQ_INT(j.pages[0].num_passes, 0);
  ASSERT_EQ_INT(j.pages[0].num_bands, 20);
  ASSERT_EQ_INT(j.pages[0].feed_total, 291760);
  ASSERT_EQ_INT(info.len, m.n - 4615 - 3);
  ASSERT_TRUE(info.release > 0 && info.release <= info.len);
  hbpd_free(&j);
  free(m.d);
}

// Bands are 344 lines (172 rows), the last one 340 (170 rows). A turned page
// starts with the short one. A pass of 209 rows that starts with the page is
// sent in the second band; one that starts in row 135 is sent with row 343,
// the first of the third band on a turned page only.
TEST(band_markers) {
  brj_hbp_settings_t s = settings(A4, "stationery", true, false);
  for (int turned = 0; turned < 2; turned++) {
    membuf_t m = {0};
    hbpd_job_t j;
    spec_t p = {.from = 134, .to = 600, .rows = 600, .ink = -1};
    ASSERT_TRUE(run_job(&s, &p, turned ? 2 : 0, turned, &m, NULL, &j));
    ASSERT_EQ_INT(j.pages[0].num_bands, 20);
    ASSERT_EQ_INT(j.pages[0].passes[0].bands_before, turned ? 3 : 2);
    hbpd_free(&j);
    free(m.d);
  }
}

// Ink above both limits: D FF; light ink: D 00. Greyscale, photo paper and
// envelopes have no D of their own before a pass.
TEST(direction_byte) {
  static const struct {
    const char *media, *type;
    bool color;
    int ink, D;
  } t[] = {{A4, "stationery", true, 1000, 0xFF},
           {A4, "stationery", true, 100, 0x00},
           {A4, "stationery", false, 1000, -1},
           {A4, "photographic-glossy", true, 1000, -1},
           {"iso_dl_110x220mm", "stationery", true, 1000, -1}};
  for (size_t i = 0; i < sizeof t / sizeof *t; i++) {
    brj_hbp_settings_t s = settings(t[i].media, t[i].type, t[i].color, false);
    spec_t p = {.from = 0, .to = 209, .rows = 209, .ink = t[i].ink};
    membuf_t m = {0};
    hbpd_job_t j;
    ASSERT_TRUE(run_job(&s, &p, 0, false, &m, NULL, &j));
    ASSERT_TRUE(j.pages[0].num_passes > 0);
    ASSERT_EQ_INT(j.pages[0].passes[0].D, t[i].D);
    hbpd_free(&j);
    free(m.d);
  }
}

TEST(rows_past_the_page_are_dropped) {
  brj_hbp_settings_t s = settings(A4, "stationery", false, false);
  spec_t p = {.from = 0, .to = 5000, .rows = 5000, .ink = -1};
  membuf_t m = {0};
  hbpd_job_t j;
  ASSERT_TRUE(run_job(&s, &p, 0, false, &m, NULL, &j));
  size_t inked = 0;
  for (size_t q = 0; q < j.pages[0].num_passes; q++)
    for (unsigned i = 0; i < j.pages[0].passes[q].slots; i++)
      inked += j.pages[0].passes[q].rows[i] != NULL;
  ASSERT_EQ_INT(inked, 3438);
  hbpd_free(&j);
  free(m.d);
}

TEST(write_failure_propagates) {
  brj_hbp_settings_t s = settings(A4, "stationery", true, false);
  membuf_t m = {.fail_after = 20000};
  brj_hbp_writer_t *w = brj_hbp_writer_new(&s, mem_write, &m);
  spec_t p = {.from = 0, .to = 3438, .rows = 3438, .ink = -1};
  ASSERT_TRUE(brj_hbp_write_prologue(mem_write, &m, false));
  bool ok = brj_hbp_writer_page_begin(w, 0, false) && write_rows(w, &s, &p) &&
            brj_hbp_writer_page_end(w, NULL);
  ASSERT_TRUE(!ok);
  ASSERT_TRUE(!brj_hbp_writer_page_end(w, NULL)); // stays failed
  brj_hbp_writer_free(w);
  free(m.d);
}

// Full pages of every size, border and mode, and a page with ink in its
// middle only.
TEST(every_dot_once) {
  static const struct {
    const char *type;
    brj_mode_t mode;
  } modes[] = {{"stationery", BRJ_MODE_DRAFT},
               {"stationery", BRJ_MODE_NORMAL},
               {"stationery", BRJ_MODE_PHOTO},
               {"photographic-glossy", BRJ_MODE_SMALL},
               {"photographic-glossy", BRJ_MODE_FINE},
               {"transparency", BRJ_MODE_FINE},
               {"photographic-glossy", BRJ_MODE_BEST}};
  const brj_model_t *mdl = brj_model_j470dw();
  int checked = 0;
  for (size_t i = 0; i < mdl->num_sizes; i++)
    for (size_t t = 0; t < sizeof modes / sizeof *modes; t++)
      for (int bl = 0; bl < 2; bl++) {
        const brj_media_size_t *z = &mdl->sizes[i];
        // The many rows of the fine modes: the smallest sheet stands for all.
        bool fine = t > 1, small = !strcmp(z->pwg_name, "oe_photo-l_3.5x5in"),
             c5 = !strcmp(z->pwg_name, "iso_c5_162x229mm");
        // Borderless Best: Brother's masks don't start with an input row, so
        // some dots print twice and some never.
        if (bl && modes[t].mode == BRJ_MODE_BEST)
          continue;
        if ((bl && !z->borderless) || (fine && !small && !(c5 && t == 2)))
          continue;
        brj_hbp_settings_t s = settings(z->pwg_name, modes[t].type, true, bl);
        if (s.borderless != (bool)bl)
          continue;
        brj_hbp_set_mode(&s, modes[t].mode);
        unsigned n = data_rows(&s), feed[2];
        spec_t p[2] = {{0, n, n, -1, !s.use_k}, {n / 2, n / 2 + 300, n, -1, !s.use_k}};
        for (int k = 0; k < 2; k++) {
          membuf_t m = {0};
          hbpd_job_t j;
          if (!run_job(&s, &p[k], 0, false, &m, NULL, &j))
            TEST_FAIL_("%s bl=%d mode %zu: job failed", z->pwg_name, bl, t);
          const char *bad = check_dots(&s, &j.pages[0], &p[k]);
          feed[k] = j.pages[0].feed_total;
          for (size_t f = 0; f < j.pages[0].num_feeds; f++)
            if (j.pages[0].feeds[f] > 0x7FFF)
              bad = "a feed too long";
          hbpd_free(&j);
          free(m.d);
          if (bad)
            TEST_FAIL_("%s bl=%d mode %zu page %d: %s", z->pwg_name, bl, t, k, bad);
        }
        // A Normal page's last pass may start so low that it ends the feeding.
        bool follow = s.passes->kind == BRJ_PASS_FOLLOW;
        if (follow ? feed[0] > feed[1] || feed[1] - feed[0] >= 209 * 80
                   : feed[0] != feed[1])
          TEST_FAIL_("%s bl=%d mode %zu: feeds %u and %u", z->pwg_name, bl, t,
                     feed[0], feed[1]);
        checked++;
      }
  ASSERT_TRUE(checked >= 40);
}

RUN_TESTS()
