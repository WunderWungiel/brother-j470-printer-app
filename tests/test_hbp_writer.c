// SPDX-License-Identifier: GPL-3.0-or-later
// HBP stream writer and pass scheduler (hbp.md §4, §7).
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

static size_t row_bytes(const brj_hbp_settings_t *s) {
  return s->width_px * s->bits / 8;
}

static unsigned num_planes(const brj_hbp_settings_t *s) {
  return s->color ? 4 : 1;
}

// A page as a list of rows: row k has ink in plane mask[k] (bit i = plane i),
// with the row index in bytes 0-1 and 0x11 elsewhere in byte 2.
typedef struct {
  const brj_hbp_settings_t *s;
  unsigned rows;
  const uint8_t *mask; // NULL: rows given by mask_fn
  uint8_t (*mask_fn)(unsigned k);
} page_spec_t;

static void fill_row(uint8_t *buf, size_t rb, unsigned k) {
  memset(buf, 0, rb);
  buf[0] = (uint8_t)(0x80 | (k >> 8));
  buf[1] = (uint8_t)(k & 0xFF);
  buf[2] = 0x11;
}

static bool write_page(brj_hbp_writer_t *w, const page_spec_t *p,
                       size_t *max_buffered) {
  size_t rb = row_bytes(p->s);
  uint8_t *bufs[4];
  for (int i = 0; i < 4; i++)
    bufs[i] = malloc(rb);
  bool ok = true;
  for (unsigned k = 0; k < p->rows && ok; k++) {
    uint8_t m = p->mask ? p->mask[k] : p->mask_fn(k);
    const uint8_t *planes[4] = {0};
    for (unsigned i = 0; i < num_planes(p->s); i++)
      if (m & (1u << i)) {
        fill_row(bufs[i], rb, k);
        planes[i] = bufs[i];
      }
    ok = brj_hbp_writer_row(w, m ? planes : NULL);
    if (max_buffered && brj_hbp_writer_buffered_rows(w) > *max_buffered)
      *max_buffered = brj_hbp_writer_buffered_rows(w);
  }
  for (int i = 0; i < 4; i++)
    free(bufs[i]);
  return ok;
}

// One-page job with the given rows; parses it into j.
static bool run_job(const brj_hbp_settings_t *s, const page_spec_t *p,
                    int side, bool rotated, membuf_t *m, hbpd_job_t *j) {
  brj_hbp_writer_t *w = brj_hbp_writer_new(s, mem_write, m);
  if (!w)
    return false;
  bool ok = brj_hbp_write_prologue(mem_write, m) &&
            brj_hbp_writer_page_begin(w, side, rotated) &&
            (!p || write_page(w, p, NULL)) && brj_hbp_writer_page_end(w) &&
            brj_hbp_write_epilogue(mem_write, m);
  brj_hbp_writer_free(w);
  if (!ok)
    return false;
  if (!hbpd_parse(m->d, m->n, j)) {
    fprintf(stderr, "  parse: %s\n", j->error);
    return false;
  }
  return true;
}

static unsigned pass_pos(const hbpd_page_t *pg, size_t q) {
  unsigned pos = 0;
  for (size_t i = 0; i <= q; i++)
    pos += pg->passes[i].feed_before;
  return pos;
}

// Decodes slot of a pass and returns the row index stored in it, or -1 if
// the payload isn't a fill_row() row of width rb.
static long slot_row_index(const hbpd_pass_t *ps, unsigned slot, size_t rb) {
  if (!ps->rows[slot])
    return -1;
  uint8_t *out = calloc(1, rb);
  size_t n = hbpd_unpack_row(ps->rows[slot], ps->row_len[slot], out, rb);
  long k = -1;
  if (n != SIZE_MAX && n >= 3 && (out[0] & 0x80) && out[2] == 0x11) {
    k = ((long)(out[0] & 0x7F) << 8) | out[1];
    for (size_t i = 3; i < rb; i++)
      if (out[i])
        k = -1;
  }
  free(out);
  return k;
}

// Checks that every inked (row, plane) of the spec appears exactly once,
// at position y0 + step*k, and nothing else is inked. Returns the number
// of inked rows found, or -1 on a mismatch (after printing why).
static long check_rows(const brj_hbp_settings_t *s, const hbpd_page_t *pg,
                       const page_spec_t *p, unsigned y0, unsigned step) {
  unsigned np = num_planes(s);
  size_t rb = row_bytes(s);
  unsigned char *seen = calloc((size_t)p->rows * np, 1);
  long found = 0;
  for (size_t q = 0; q < pg->num_passes; q++) {
    const hbpd_pass_t *ps = &pg->passes[q];
    unsigned pos = pass_pos(pg, q);
    if (ps->slots != s->rows_per_pass * np) {
      fprintf(stderr, "  pass %zu has %u slots\n", q, ps->slots);
      free(seen);
      return -1;
    }
    for (unsigned slot = 0; slot < ps->slots; slot++) {
      if (!ps->rows[slot])
        continue;
      long k = slot_row_index(ps, slot, rb);
      unsigned y = pos + 80 * (slot / np), plane = slot % np;
      if (k < 0 || (unsigned)k >= p->rows || y != y0 + step * (unsigned)k ||
          seen[(size_t)k * np + plane]) {
        fprintf(stderr, "  pass %zu @%u slot %u: row %ld at y %u (want %u)\n",
                q, pos, slot, k, y, k >= 0 ? y0 + step * (unsigned)k : 0);
        free(seen);
        return -1;
      }
      seen[(size_t)k * np + plane] = 1;
      found++;
    }
  }
  for (unsigned k = 0; k < p->rows; k++) {
    uint8_t m = p->mask ? p->mask[k] : p->mask_fn(k);
    for (unsigned i = 0; i < np; i++)
      if (((m >> i) & 1) != seen[(size_t)k * np + i]) {
        fprintf(stderr, "  row %u plane %u: inked %d, found %d\n", k, i,
                (m >> i) & 1, seen[(size_t)k * np + i]);
        free(seen);
        return -1;
      }
  }
  free(seen);
  return found;
}

static unsigned max_feed(const hbpd_job_t *j) {
  unsigned mx = 0;
  for (size_t p = 0; p < j->num_pages; p++)
    for (size_t i = 0; i < j->pages[p].num_feeds; i++)
      if (j->pages[p].feeds[i] > mx)
        mx = j->pages[p].feeds[i];
  return mx;
}

static uint8_t all_k(unsigned k) { (void)k; return 8; }
static uint8_t all_cmy(unsigned k) { (void)k; return 7; }
static uint8_t first_plane(unsigned k) { (void)k; return 1; } // K in mono

// --- tests -----------------------------------------------------------------

TEST(writer_framing) {
  brj_hbp_settings_t s = settings(A4, "stationery", true, false);
  membuf_t m = {0};
  hbpd_job_t j;
  ASSERT_TRUE(run_job(&s, NULL, 0, false, &m, &j));
  ASSERT_TRUE(m.n > 4608 + 7);
  for (size_t i = 0; i < 4608; i++)
    if (m.d[i])
      TEST_FAIL_("byte %zu is not NUL", i);
  static const uint8_t head[] = {0x1B, 0x7C, 0x01, 0x00, 0x0C, 0x1B, 0x40};
  ASSERT_TRUE(memcmp(m.d + 4608, head, sizeof head) == 0);
  static const uint8_t tail[] = {0x0C, 0x1B, 0x40};
  ASSERT_TRUE(memcmp(m.d + m.n - 3, tail, 3) == 0);
  ASSERT_EQ_INT(j.num_pages, 1);
  hbpd_free(&j);
  free(m.d);
}

TEST(writer_header_a4) {
  brj_hbp_settings_t s = settings(A4, "stationery", true, false);
  membuf_t m = {0};
  hbpd_job_t j;
  ASSERT_TRUE(run_job(&s, NULL, 0, false, &m, &j));
  const hbpd_header_t *h = &j.pages[0].h;
  ASSERT_EQ_INT(h->s, 1);
  ASSERT_EQ_INT(h->S[0], 63);
  ASSERT_EQ_INT(h->S[1], 74);
  ASSERT_EQ_INT(h->S[2], 70);
  ASSERT_EQ_INT(h->S[3], 11);
  ASSERT_EQ_INT(h->media, 0);
  ASSERT_EQ_INT(h->thickness, 0);
  ASSERT_EQ_INT(h->I, 0x41);
  ASSERT_EQ_INT(h->R[0], 2);
  ASSERT_EQ_INT(h->R[1], 1);
  ASSERT_EQ_INT(h->P[0], 0x80);
  ASSERT_EQ_INT(h->P[1], 1);
  ASSERT_EQ_INT(h->P[2], 0xD1);
  ASSERT_EQ_INT(h->US[0], 2);
  ASSERT_EQ_INT(h->US[1], 1);
  ASSERT_EQ_INT(h->US[2], 0);
  ASSERT_EQ_INT(h->US[3], 0x51);
  ASSERT_TRUE(!h->bidir_off);
  ASSERT_TRUE(!h->has_duplex);
  hbpd_free(&j);
  free(m.d);
}

// Byte-exact header of duplex-long.hbp page 1 (hbp.md §4.2).
TEST(writer_header_bytes_exact) {
  brj_hbp_settings_t s = settings(A4, "stationery", true, false);
  membuf_t m = {0};
  hbpd_job_t j;
  ASSERT_TRUE(run_job(&s, NULL, 1, true, &m, &j));
  static const uint8_t want[] = {
      0x1b, 0x7c, 0x01, 0x00, 0x0c, 0x52, 0x02, 0x01, 0x49, 0x41, 0x4d, 0x08,
      0x44, 0x00, 0x4e, 0x04, 0x00, 0x4e, 0x05, 0x00, 0x50, 0x80, 0x01, 0xd1,
      0x54, 0x03, 0x73, 0x01, 0x53, 0x4a, 0x00, 0x3f, 0x00, 0x46, 0x00, 0x0b,
      0x00, 0x32, 0x53, 0x00, 0x32, 0x52, 0x01, 0x79, 0x00, 0x55, 0x53, 0x04,
      0x00, 0x02, 0x01, 0x00, 0x51, 0x59, 0x00, 0x00, 0x58};
  ASSERT_TRUE(m.n > 4615 + sizeof want + 4610 + 2);
  ASSERT_TRUE(memcmp(m.d + 4615, want, sizeof want) == 0);
  size_t b = 4615 + sizeof want;
  for (size_t i = 0; i < 4610; i++)
    if (m.d[b + i])
      TEST_FAIL_("header NUL %zu missing", i);
  ASSERT_EQ_INT(m.d[b + 4610], 'I');
  ASSERT_EQ_INT(m.d[b + 4611], 0x41);
  hbpd_free(&j);
  free(m.d);
}

TEST(writer_blank_page) {
  brj_hbp_settings_t s = settings(A4, "stationery", true, false);
  membuf_t m = {0};
  hbpd_job_t j;
  page_spec_t p = {&s, 3434, NULL, NULL};
  uint8_t *mask = calloc(p.rows, 1);
  p.mask = mask;
  ASSERT_TRUE(run_job(&s, &p, 0, false, &m, &j));
  ASSERT_EQ_INT(j.pages[0].num_passes, 0);
  ASSERT_EQ_INT(j.pages[0].feed_total, 291440);
  hbpd_free(&j);
  free(mask);
  free(m.d);
}

TEST(writer_plain_band) {
  brj_hbp_settings_t s = settings(A4, "stationery", true, false);
  uint8_t mask[418] = {0};
  mask[0] = 8;
  mask[209] = 8;
  page_spec_t p = {&s, 418, mask, NULL};
  membuf_t m = {0};
  hbpd_job_t j;
  ASSERT_TRUE(run_job(&s, &p, 0, false, &m, &j));
  const hbpd_page_t *pg = &j.pages[0];
  ASSERT_EQ_INT(pg->num_passes, 2);
  ASSERT_EQ_INT(pg->passes[0].slots, 836);
  ASSERT_EQ_INT(pg->passes[1].slots, 836);
  ASSERT_EQ_INT(pg->passes[0].feed_before, 16720);
  ASSERT_EQ_INT(pg->passes[1].feed_before, 16720);
  ASSERT_EQ_INT(slot_row_index(&pg->passes[0], 3, row_bytes(&s)), 0);
  for (unsigned i = 0; i < 836; i++)
    if (i != 3 && (pg->passes[0].rows[i] || pg->passes[1].rows[i]))
      TEST_FAIL_("slot %u not Z", i);
  ASSERT_EQ_INT(check_rows(&s, pg, &p, 16720, 80), 2);
  ASSERT_EQ_INT(pg->feed_total, 291440);
  // K-only passes on a bidirectional colour page carry D 00.
  ASSERT_EQ_INT(pg->passes[0].D, 0x00);
  hbpd_free(&j);
  free(m.d);
}

TEST(writer_plain_skip_blank_band) {
  brj_hbp_settings_t s = settings(A4, "stationery", true, false);
  uint8_t mask[627] = {0};
  mask[0] = 1;
  mask[418] = 2;
  page_spec_t p = {&s, 627, mask, NULL};
  membuf_t m = {0};
  hbpd_job_t j;
  ASSERT_TRUE(run_job(&s, &p, 0, false, &m, &j));
  const hbpd_page_t *pg = &j.pages[0];
  ASSERT_EQ_INT(pg->num_passes, 2);
  ASSERT_EQ_INT(pg->passes[1].feed_before, 33440);
  ASSERT_EQ_INT(check_rows(&s, pg, &p, 16720, 80), 2);
  ASSERT_EQ_INT(pg->passes[0].D, 0xFF); // colour ink
  hbpd_free(&j);
  free(m.d);
}

// hbp.md §7.2: a plain bordered pass starts on the first inked line.
TEST(writer_plain_starts_on_first_ink) {
  brj_hbp_settings_t s = settings(A4, "stationery", true, false);
  uint8_t mask[700] = {0};
  mask[300] = 8;  // pass 1 at 16720 + 300*80
  mask[508] = 8;  // same pass (300 + 208)
  mask[509] = 8;  // next pass
  page_spec_t p = {&s, 700, mask, NULL};
  membuf_t m = {0};
  hbpd_job_t j;
  ASSERT_TRUE(run_job(&s, &p, 0, false, &m, &j));
  const hbpd_page_t *pg = &j.pages[0];
  ASSERT_EQ_INT(pg->num_passes, 2);
  ASSERT_EQ_INT(pass_pos(pg, 0), 16720 + 300 * 80);
  ASSERT_EQ_INT(pass_pos(pg, 1), 16720 + 509 * 80);
  ASSERT_EQ_INT(check_rows(&s, pg, &p, 16720, 80), 3);
  hbpd_free(&j);
  free(m.d);
}

// hbp.md §7.3: when the last band reaches past T_end there is no final F.
TEST(writer_plain_last_band_past_end) {
  brj_hbp_settings_t s = settings(A4, "stationery", false, false);
  uint8_t mask[3434] = {0};
  mask[3433] = 1;
  page_spec_t p = {&s, 3434, mask, NULL};
  membuf_t m = {0};
  hbpd_job_t j;
  ASSERT_TRUE(run_job(&s, &p, 0, false, &m, &j));
  const hbpd_page_t *pg = &j.pages[0];
  ASSERT_EQ_INT(pg->num_passes, 1);
  ASSERT_EQ_INT(pg->h.I, 0x40);
  ASSERT_EQ_INT(pg->passes[0].slots, 209);
  ASSERT_EQ_INT(pg->passes[0].D, -1); // mono: no per-pass D
  ASSERT_EQ_INT(pg->feed_total, 16720 + 3433 * 80);
  ASSERT_EQ_INT(check_rows(&s, pg, &p, 16720, 80), 1);
  hbpd_free(&j);
  free(m.d);
}

TEST(writer_rotated_swaps_S) {
  brj_hbp_settings_t s = settings(A4, "stationery", true, false);
  membuf_t m = {0};
  hbpd_job_t j;
  ASSERT_TRUE(run_job(&s, NULL, 0, true, &m, &j));
  const hbpd_header_t *h = &j.pages[0].h;
  ASSERT_EQ_INT(h->S[0], 74);
  ASSERT_EQ_INT(h->S[1], 63);
  ASSERT_EQ_INT(h->S[2], 70);
  ASSERT_EQ_INT(h->S[3], 11);
  hbpd_free(&j);
  free(m.d);
}

TEST(writer_duplex_side) {
  brj_hbp_settings_t s = settings(A4, "stationery", true, false);
  membuf_t m = {0};
  hbpd_job_t j;
  ASSERT_TRUE(run_job(&s, NULL, 2, false, &m, &j));
  const hbpd_header_t *h = &j.pages[0].h;
  ASSERT_TRUE(h->has_duplex);
  ASSERT_EQ_INT(h->dup_side, 2);
  ASSERT_EQ_INT(h->dup_mode, 0);
  hbpd_free(&j);
  free(m.d);
}

TEST(writer_hq_interleave) {
  brj_hbp_settings_t s = settings(A4, "photographic-glossy", true, false);
  ASSERT_EQ_INT(s.mode, BRJ_HBP_HQ);
  page_spec_t p = {&s, 1624, NULL, all_cmy};
  membuf_t m = {0};
  hbpd_job_t j;
  ASSERT_TRUE(run_job(&s, &p, 0, false, &m, &j));
  const hbpd_page_t *pg = &j.pages[0];
  ASSERT_EQ_INT(pg->h.I, 0x31);
  ASSERT_EQ_INT(pg->h.P[1], 7);
  ASSERT_EQ_INT(check_rows(&s, pg, &p, 16165, 10), 1624 * 3);
  ASSERT_TRUE(pg->num_passes > 8);
  ASSERT_EQ_INT(pass_pos(pg, 0), 1015);
  for (size_t q = 1; q < pg->num_passes; q++)
    if (pg->passes[q].feed_before != 2030)
      TEST_FAIL_("pass %zu feed %u", q, pg->passes[q].feed_before);
  for (size_t q = 0; q < pg->num_passes; q++) {
    ASSERT_EQ_INT(pg->passes[q].slots, 812);
    ASSERT_EQ_INT(pg->passes[q].D, -1); // HQ: no per-pass D
  }
  for (size_t i = 0; i < pg->num_feeds; i++)
    ASSERT_EQ_INT(pg->feeds[i], 1015); // HQ bordered ladder
  ASSERT_EQ_INT(pg->feed_total, 290290);
  hbpd_free(&j);
  free(m.d);
}

// A full HQ bordered page: every line is printed once, nothing is dropped.
TEST(writer_hq_full_page) {
  brj_hbp_settings_t s = settings(A4, "photographic-glossy", true, false);
  page_spec_t p = {&s, 6868 * 4, NULL, all_cmy};
  membuf_t m = {0};
  hbpd_job_t j;
  ASSERT_TRUE(run_job(&s, &p, 0, false, &m, &j));
  ASSERT_EQ_INT(check_rows(&s, &j.pages[0], &p, 16165, 10), 6868L * 4 * 3);
  ASSERT_EQ_INT(j.pages[0].feed_total, 290290);
  hbpd_free(&j);
  free(m.d);
}

// HQ borderless with ink from row 0: ramp-in 13015 + 430 i, then the grid;
// ramp-out of 910 steps; every line printed once (hbp.md §7.2).
TEST(writer_hq_borderless_ramps) {
  brj_hbp_settings_t s = settings(A4, "photographic-glossy", true, true);
  ASSERT_TRUE(s.borderless);
  page_spec_t p = {&s, 7000 * 4, NULL, all_cmy};
  membuf_t m = {0};
  hbpd_job_t j;
  ASSERT_TRUE(run_job(&s, &p, 0, false, &m, &j));
  const hbpd_page_t *pg = &j.pages[0];
  ASSERT_EQ_INT(pg->h.P[1], 0);
  ASSERT_EQ_INT(pg->h.P[2], 0xCA);
  for (size_t q = 0; q < 8; q++)
    ASSERT_EQ_INT(pass_pos(pg, q), 13015 + 430 * q);
  ASSERT_EQ_INT(pass_pos(pg, 8), 17255);
  ASSERT_EQ_INT(pg->feeds[0], 13015);
  ASSERT_EQ_INT(pg->feeds[1], 215);
  // Ramp-out (A4): G_last = T_end - 10570, then 1470, then 910 x 10.
  size_t n = pg->num_passes;
  ASSERT_EQ_INT(pass_pos(pg, n - 1), 295785);
  ASSERT_EQ_INT(pass_pos(pg, n - 12), 295785 - 10570);
  ASSERT_EQ_INT(pg->passes[n - 11].feed_before, 1470);
  for (size_t q = n - 10; q < n; q++)
    ASSERT_EQ_INT(pg->passes[q].feed_before, 910);
  ASSERT_EQ_INT(pg->feeds[pg->num_feeds - 1], 0); // F 0 to T_end
  ASSERT_EQ_INT(pg->feed_total, 295785);
  long rows = check_rows(&s, pg, &p, 16165, 10);
  ASSERT_TRUE(rows > 0);
  hbpd_free(&j);
  free(m.d);
}

// blp-*: ink starting lower gets no ramp-in; the first pass follows the
// bordered rule on the borderless grid (21315 for ink from 35805).
TEST(writer_hq_borderless_late_start) {
  brj_hbp_settings_t s = settings(A4, "photographic-glossy", true, true);
  unsigned k0 = (35805 - 16165) / 10;
  uint8_t *mask = calloc(k0 + 500, 1);
  for (unsigned k = k0; k < k0 + 500; k++)
    mask[k] = 7;
  page_spec_t p = {&s, k0 + 500, mask, NULL};
  membuf_t m = {0};
  hbpd_job_t j;
  ASSERT_TRUE(run_job(&s, &p, 0, false, &m, &j));
  const hbpd_page_t *pg = &j.pages[0];
  ASSERT_EQ_INT(pass_pos(pg, 0), 21315);
  ASSERT_EQ_INT(check_rows(&s, pg, &p, 16165, 10), 500 * 3);
  hbpd_free(&j);
  free(mask);
  free(m.d);
}

// bl-*-glossy: ink from row 0 down to 21125 is printed by the ramp-in
// passes alone, though grid passes 17255 and 19285 also cover it; a line
// goes to a ramp-in pass whenever one covers it (hbp.md §7.2).
TEST(writer_hq_borderless_ramp_in_priority) {
  brj_hbp_settings_t s = settings(A4, "photographic-glossy", true, true);
  unsigned rows = (21125 - 16165) / 10 + 1;
  uint8_t *mask = malloc(rows);
  memset(mask, 7, rows);
  page_spec_t p = {&s, rows, mask, NULL};
  membuf_t m = {0};
  hbpd_job_t j;
  ASSERT_TRUE(run_job(&s, &p, 0, false, &m, &j));
  const hbpd_page_t *pg = &j.pages[0];
  ASSERT_EQ_INT(pg->num_passes, 8);
  for (size_t q = 0; q < 8; q++)
    ASSERT_EQ_INT(pass_pos(pg, q), 13015 + 430 * q);
  ASSERT_EQ_INT(check_rows(&s, pg, &p, 16165, 10), (long)rows * 3);
  hbpd_free(&j);
  free(mask);
  free(m.d);
}

// Transparencies: grid 2030 k, lines at 16170 + 10 k (md-transp-normal).
TEST(writer_hq_transparency) {
  brj_hbp_settings_t s = settings(A4, "transparency", true, false);
  ASSERT_EQ_INT(s.R[1], 4);
  page_spec_t p = {&s, 3000, NULL, all_cmy};
  membuf_t m = {0};
  hbpd_job_t j;
  ASSERT_TRUE(run_job(&s, &p, 0, false, &m, &j));
  const hbpd_page_t *pg = &j.pages[0];
  ASSERT_EQ_INT(pass_pos(pg, 0) % 2030, 0);
  ASSERT_EQ_INT(check_rows(&s, pg, &p, 16170, 10), 3000 * 3);
  for (size_t i = 0; i < pg->num_feeds; i++)
    ASSERT_EQ_INT(pg->feeds[i], 2030);
  ASSERT_EQ_INT(pg->feed_total, 290290);
  hbpd_free(&j);
  free(m.d);
}

TEST(writer_hq_mono_k_plane_blank) {
  brj_hbp_request_t rq = {0};
  rq.media = A4;
  rq.media_type = "photographic-glossy";
  rq.color = false;
  rq.quality = IPP_QUALITY_NORMAL;
  brj_hbp_settings_t s;
  char err[256];
  ASSERT_TRUE(brj_hbp_resolve(brj_model_j470dw(), &rq, &s, err, sizeof err));
  page_spec_t p = {&s, 100, NULL, all_cmy};
  membuf_t m = {0};
  hbpd_job_t j;
  ASSERT_TRUE(run_job(&s, &p, 0, false, &m, &j));
  ASSERT_EQ_INT(j.pages[0].h.I, 0x31);
  ASSERT_EQ_INT(check_rows(&s, &j.pages[0], &p, 16165, 10), 300);
  hbpd_free(&j);
  free(m.d);
}

TEST(writer_hq_bounded_buffer) {
  brj_hbp_settings_t s = settings(A4, "photographic-glossy", true, false);
  membuf_t m = {0};
  brj_hbp_writer_t *w = brj_hbp_writer_new(&s, mem_write, &m);
  ASSERT_TRUE(w);
  page_spec_t p = {&s, 20000, NULL, all_cmy};
  size_t mx = 0;
  ASSERT_TRUE(brj_hbp_write_prologue(mem_write, &m));
  ASSERT_TRUE(brj_hbp_writer_page_begin(w, 0, false));
  ASSERT_TRUE(write_page(w, &p, &mx));
  ASSERT_TRUE(mx > 0);
  ASSERT_TRUE(mx <= 1624);
  ASSERT_TRUE(brj_hbp_writer_page_end(w));
  ASSERT_EQ_INT(brj_hbp_writer_buffered_rows(w), 0);
  brj_hbp_writer_free(w);
  free(m.d);
}

TEST(writer_plain_bounded_buffer) {
  brj_hbp_settings_t s = settings(A4, "stationery", true, false);
  membuf_t m = {0};
  brj_hbp_writer_t *w = brj_hbp_writer_new(&s, mem_write, &m);
  page_spec_t p = {&s, 3434, NULL, all_k};
  size_t mx = 0;
  ASSERT_TRUE(brj_hbp_writer_page_begin(w, 0, false));
  ASSERT_TRUE(write_page(w, &p, &mx));
  ASSERT_TRUE(mx <= 209);
  ASSERT_TRUE(brj_hbp_writer_page_end(w));
  brj_hbp_writer_free(w);
  free(m.d);
}

TEST(writer_short_page) {
  brj_hbp_settings_t s = settings(A4, "stationery", true, false);
  page_spec_t p = {&s, 5, NULL, all_k};
  membuf_t m = {0};
  hbpd_job_t j;
  ASSERT_TRUE(run_job(&s, &p, 0, false, &m, &j));
  ASSERT_EQ_INT(j.pages[0].num_passes, 1);
  ASSERT_EQ_INT(j.pages[0].feed_total, 291440);
  ASSERT_EQ_INT(check_rows(&s, &j.pages[0], &p, 16720, 80), 5);
  hbpd_free(&j);
  free(m.d);
}

// Rows beyond the imageable height are dropped, not overrun.
TEST(writer_rows_past_page_dropped) {
  brj_hbp_settings_t s = settings(A4, "stationery", false, false);
  page_spec_t p = {&s, 5000, NULL, first_plane};
  membuf_t m = {0};
  brj_hbp_writer_t *w = brj_hbp_writer_new(&s, mem_write, &m);
  ASSERT_TRUE(brj_hbp_write_prologue(mem_write, &m));
  ASSERT_TRUE(brj_hbp_writer_page_begin(w, 0, false));
  ASSERT_TRUE(write_page(w, &p, NULL));
  ASSERT_TRUE(brj_hbp_writer_page_end(w));
  ASSERT_TRUE(brj_hbp_write_epilogue(mem_write, &m));
  brj_hbp_writer_free(w);
  hbpd_job_t j;
  ASSERT_TRUE(hbpd_parse(m.d, m.n, &j));
  size_t inked = 0;
  for (size_t q = 0; q < j.pages[0].num_passes; q++)
    for (unsigned i = 0; i < j.pages[0].passes[q].slots; i++)
      inked += j.pages[0].passes[q].rows[i] != NULL;
  ASSERT_EQ_INT(inked, 3434);
  hbpd_free(&j);
  free(m.d);
}

TEST(writer_feed_split) {
  membuf_t m = {0};
  hbpd_job_t j;
  brj_hbp_settings_t s = settings(A4, "stationery", true, false);
  uint8_t mask[3434] = {0};
  mask[0] = 8;
  mask[3000] = 8;
  page_spec_t p = {&s, 3434, mask, NULL};
  ASSERT_TRUE(run_job(&s, &p, 0, false, &m, &j));
  ASSERT_TRUE(max_feed(&j) <= 0x7FFF);
  ASSERT_EQ_INT(j.pages[0].passes[1].feed_before, 3000 * 80);
  ASSERT_EQ_INT(j.pages[0].feed_total, 291440);
  hbpd_free(&j);
  free(m.d);
  m = (membuf_t){0};
  ASSERT_TRUE(run_job(&s, NULL, 0, false, &m, &j)); // blank page
  ASSERT_TRUE(max_feed(&j) <= 0x7FFF);
  hbpd_free(&j);
  free(m.d);
}

// Envelopes: passes on the fixed grid 16800 j, 210 rows (hbp.md §7.2).
TEST(writer_envelope_grid) {
  brj_hbp_settings_t s = settings("iso_dl_110x220mm", "stationery", true, false);
  ASSERT_EQ_INT(s.rows_per_pass, 210);
  uint8_t mask[600] = {0};
  mask[5] = 8;
  mask[215] = 1;
  page_spec_t p = {&s, 600, mask, NULL};
  membuf_t m = {0};
  hbpd_job_t j;
  ASSERT_TRUE(run_job(&s, &p, 0, false, &m, &j));
  const hbpd_page_t *pg = &j.pages[0];
  ASSERT_EQ_INT(pg->h.thickness, 4);
  ASSERT_EQ_INT(pg->num_passes, 2);
  ASSERT_EQ_INT(pass_pos(pg, 0), 16800);
  ASSERT_EQ_INT(pass_pos(pg, 1), 33600);
  ASSERT_EQ_INT(pg->passes[0].slots, 840);
  ASSERT_EQ_INT(check_rows(&s, pg, &p, 16800, 80), 2);
  ASSERT_EQ_INT(pg->feed_total, 166720);
  hbpd_free(&j);
  free(m.d);
}

// Plain borderless: band passes at 12720 + 16800 b, half-bands from
// Zb = T_end - 8400, last pass at T_end (edge-a4-bl).
TEST(writer_plain_borderless) {
  brj_hbp_settings_t s = settings(A4, "stationery", true, true);
  ASSERT_TRUE(s.borderless);
  page_spec_t p = {&s, 3500, NULL, all_k};
  membuf_t m = {0};
  hbpd_job_t j;
  ASSERT_TRUE(run_job(&s, &p, 0, false, &m, &j));
  const hbpd_page_t *pg = &j.pages[0];
  ASSERT_EQ_INT(pass_pos(pg, 0), 12720);
  // Row 0 of the page sits 51 nozzles into the first pass.
  ASSERT_TRUE(pg->passes[0].rows[51 * 4 + 3] != NULL);
  ASSERT_TRUE(pg->passes[0].rows[50 * 4 + 3] == NULL);
  size_t n = pg->num_passes;
  ASSERT_EQ_INT(pass_pos(pg, n - 1), 289920);
  ASSERT_EQ_INT(pass_pos(pg, n - 2), 289920 - 8400);
  ASSERT_EQ_INT(pass_pos(pg, n - 3), 289920 - 8400 - 16800);
  ASSERT_EQ_INT(pg->feed_total, 289920);
  ASSERT_EQ_INT(check_rows(&s, pg, &p, 16800, 80), 3500);
  hbpd_free(&j);
  free(m.d);
}

TEST(writer_bidir_off_no_D) {
  brj_hbp_request_t rq = {0};
  rq.media = A4;
  rq.media_type = "stationery";
  rq.color = true;
  rq.quality = IPP_QUALITY_HIGH;
  brj_hbp_settings_t s;
  char err[256];
  ASSERT_TRUE(brj_hbp_resolve(brj_model_j470dw(), &rq, &s, err, sizeof err));
  ASSERT_TRUE(!s.bidir);
  page_spec_t p = {&s, 10, NULL, all_cmy};
  membuf_t m = {0};
  hbpd_job_t j;
  ASSERT_TRUE(run_job(&s, &p, 0, false, &m, &j));
  ASSERT_TRUE(j.pages[0].h.bidir_off);
  ASSERT_EQ_INT(j.pages[0].passes[0].D, -1);
  hbpd_free(&j);
  free(m.d);
}

TEST(writer_two_pages) {
  brj_hbp_settings_t s = settings(A4, "stationery", true, false);
  membuf_t m = {0};
  brj_hbp_writer_t *w = brj_hbp_writer_new(&s, mem_write, &m);
  page_spec_t p = {&s, 300, NULL, all_k};
  ASSERT_TRUE(brj_hbp_write_prologue(mem_write, &m));
  for (int i = 0; i < 2; i++) {
    ASSERT_TRUE(brj_hbp_writer_page_begin(w, 0, false));
    ASSERT_TRUE(write_page(w, &p, NULL));
    ASSERT_TRUE(brj_hbp_writer_page_end(w));
  }
  ASSERT_TRUE(brj_hbp_write_epilogue(mem_write, &m));
  brj_hbp_writer_free(w);
  hbpd_job_t j;
  ASSERT_TRUE(hbpd_parse(m.d, m.n, &j));
  ASSERT_EQ_INT(j.num_pages, 2);
  for (int i = 0; i < 2; i++) {
    ASSERT_EQ_INT(check_rows(&s, &j.pages[i], &p, 16720, 80), 300);
    ASSERT_EQ_INT(j.pages[i].feed_total, 291440);
  }
  hbpd_free(&j);
  free(m.d);
}

TEST(writer_write_failure_propagates) {
  brj_hbp_settings_t s = settings(A4, "stationery", true, false);
  membuf_t m = {0};
  m.fail_after = 20000;
  brj_hbp_writer_t *w = brj_hbp_writer_new(&s, mem_write, &m);
  page_spec_t p = {&s, 3434, NULL, all_k};
  ASSERT_TRUE(brj_hbp_write_prologue(mem_write, &m));
  bool ok = brj_hbp_writer_page_begin(w, 0, false) && write_page(w, &p, NULL) &&
            brj_hbp_writer_page_end(w);
  ASSERT_TRUE(!ok);
  ASSERT_TRUE(!brj_hbp_writer_page_end(w)); // stays failed
  brj_hbp_writer_free(w);
  free(m.d);
}

// Every size, border mode and quality mode: a fully inked page prints every
// line exactly once and feeds to T_end. Envelope rows below T_end can't be
// reached by a pass and are dropped (hbp.md §7.1, H600 derived from T_end).
TEST(writer_every_layout_full_page) {
  const brj_model_t *mdl = brj_model_j470dw();
  static const char *types[] = {"stationery", "photographic-glossy"};
  int checked = 0;
  for (size_t i = 0; i < mdl->num_sizes; i++) {
    const brj_media_size_t *sz = &mdl->sizes[i];
    for (int bl = 0; bl < 2; bl++) {
      if (bl && !sz->borderless)
        continue;
      for (int t = 0; t < 2; t++) {
        brj_hbp_settings_t s = settings(sz->pwg_name, types[t], true, bl);
        if (s.borderless != (bool)bl || (t == 1) != (s.mode == BRJ_HBP_HQ))
          continue; // downgraded: covered by another combination
        unsigned rows = s.mode == BRJ_HBP_HQ ? s.layout->height_px * 4
                                             : s.layout->height_px / 2;
        unsigned y0 = s.mode == BRJ_HBP_HQ ? 16165 : bl || sz->envelope ? 16800 : 16720;
        unsigned step = s.mode == BRJ_HBP_HQ ? 10 : 80;
        page_spec_t p = {&s, rows, NULL, all_cmy};
        uint8_t *mask = NULL;
        if (sz->envelope) { // only rows a pass at or above T_end reaches
          mask = calloc(rows, 1);
          for (unsigned k = 0; k < rows; k++)
            mask[k] = (y0 + step * k) / 16800 * 16800 <= s.feed_total ? 7 : 0;
          p.mask = mask;
        }
        membuf_t m = {0};
        hbpd_job_t j;
        if (!run_job(&s, &p, 0, false, &m, &j))
          TEST_FAIL_("%s bl=%d %s: job failed", sz->pwg_name, bl, types[t]);
        long got = check_rows(&s, &j.pages[0], &p, y0, step);
        unsigned feed = j.pages[0].feed_total;
        hbpd_free(&j);
        free(m.d);
        free(mask);
        if (got <= 0)
          TEST_FAIL_("%s bl=%d %s: rows mismatch", sz->pwg_name, bl, types[t]);
        // Plain bordered: the last band reaches past T_end (hbp.md §7.3).
        if (s.mode == BRJ_HBP_HQ || bl || sz->envelope)
          if (feed != s.feed_total)
            TEST_FAIL_("%s bl=%d %s: feed %u != %u", sz->pwg_name, bl,
                       types[t], feed, s.feed_total);
        checked++;
      }
    }
  }
  ASSERT_TRUE(checked >= 30);
}

RUN_TESTS()
