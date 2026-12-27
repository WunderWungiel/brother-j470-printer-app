// SPDX-License-Identifier: GPL-3.0-or-later
// HBP row compression (hbp.md §4.3) and the test decoder in hbp_decode.h.
#include "hbp_compress.h"
#include "hbp_decode.h"
#include "test.h"

#include <dirent.h>
#include <stdint.h>
#include <stdlib.h>

static size_t enc(const uint8_t *row, size_t n, uint8_t *out) {
  return brj_hbp_compress_row(row, n, out);
}

TEST(compress_zero_row) {
  uint8_t row[2404] = {0};
  uint8_t out[3000];
  // Sent when a mask removes every dot of a row: full width, no literals.
  ASSERT_EQ_INT(enc(row, sizeof row, out), 78);
  for (int i = 0; i < 77; i++)
    ASSERT_EQ_INT(out[i], 0x1F);
  ASSERT_EQ_INT(out[77], 2404 - 77 * 31);
  ASSERT_EQ_INT(enc(row, 1, out), 1);
  ASSERT_EQ_INT(out[0], 1);
}

TEST(compress_single_byte) {
  const uint8_t row[] = {0, 0, 0, 5};
  uint8_t out[16];
  ASSERT_EQ_INT(enc(row, sizeof row, out), 2);
  ASSERT_EQ_INT(out[0], 0x23);
  ASSERT_EQ_INT(out[1], 0x05);
}

TEST(compress_long_zero_run) {
  uint8_t row[41] = {0};
  row[40] = 0x11;
  uint8_t out[16];
  ASSERT_EQ_INT(enc(row, sizeof row, out), 3);
  ASSERT_EQ_INT(out[0], 0x1F);
  ASSERT_EQ_INT(out[1], 0x29);
  ASSERT_EQ_INT(out[2], 0x11);
}

TEST(compress_long_literal) {
  uint8_t row[10];
  for (int i = 0; i < 10; i++)
    row[i] = (uint8_t)(i + 1);
  uint8_t out[32];
  size_t len = enc(row, sizeof row, out);
  ASSERT_EQ_INT(len, 12); // 2 control bytes + 10 literals
  ASSERT_EQ_INT(out[0], 0xE0);
  ASSERT_EQ_INT(out[8], 0x60);
}

TEST(compress_trailing_zeros_explicit) {
  // Brother writes every row out to the full width (hbp.md §4.3): the
  // device reads a short row's tail from the bytes after it.
  uint8_t row[100] = {0};
  row[0] = 7;
  uint8_t out[16];
  ASSERT_EQ_INT(enc(row, sizeof row, out), 6);
  ASSERT_EQ_INT(out[0], 0x20);
  ASSERT_EQ_INT(out[1], 7);
  ASSERT_EQ_INT(out[2], 0x1F); // 99 zeros: 31 + 31 + 31 + 6
  ASSERT_EQ_INT(out[3], 0x1F);
  ASSERT_EQ_INT(out[4], 0x1F);
  ASSERT_EQ_INT(out[5], 0x06);
}

TEST(compress_no_zero_literals) {
  // A zero between literals is a zero run, never a literal byte.
  const uint8_t row[] = {1, 0, 2};
  uint8_t out[16];
  ASSERT_EQ_INT(enc(row, sizeof row, out), 4);
  ASSERT_EQ_INT(out[0], 0x20);
  ASSERT_EQ_INT(out[1], 1);
  ASSERT_EQ_INT(out[2], 0x21);
  ASSERT_EQ_INT(out[3], 2);
}

TEST(compress_31_zeros_then_literal) {
  // A zero field of 31 never carries literals: 0x1F, then 0x20.
  uint8_t row[32] = {0};
  row[31] = 5;
  uint8_t out[16];
  ASSERT_EQ_INT(enc(row, sizeof row, out), 3);
  ASSERT_EQ_INT(out[0], 0x1F);
  ASSERT_EQ_INT(out[1], 0x20);
  ASSERT_EQ_INT(out[2], 5);
}

// The invariants every Brother row holds (hbp.md §4.3): no 0x00 control, no
// literals with a zero field of 31, no zero literal byte, full width.
static const char *brother_form(const uint8_t *p, size_t len, size_t width) {
  size_t i = 0, o = 0;
  while (i < len) {
    uint8_t c = p[i++];
    unsigned z = c & 0x1F, l = c >> 5;
    if (c == 0)
      return "0x00 control";
    if (z == 31 && l)
      return "literals after a 31-zero field";
    for (unsigned k = 0; k < l; k++)
      if (i + k >= len || p[i + k] == 0)
        return "zero or missing literal";
    i += l;
    o += z + l;
  }
  return o == width ? NULL : "not full width";
}

static uint32_t rng_state;
static uint32_t rng(void) {
  rng_state = rng_state * 1103515245u + 12345u;
  return rng_state >> 8;
}

static bool roundtrip(const uint8_t *row, size_t n) {
  static uint8_t out[2404 + 2404 / 7 + 2], back[2404];
  size_t len = brj_hbp_compress_row(row, n, out);
  if (len > brj_hbp_compress_bound(n))
    return false;
  if (len && brother_form(out, len, n)) {
    fprintf(stderr, "  n=%zu: %s\n", n, brother_form(out, len, n));
    return false;
  }
  memset(back, 0, n);
  size_t got = hbpd_unpack_row(out, len, back, n);
  if (got == SIZE_MAX || got > n)
    return false;
  return memcmp(back, row, n) == 0;
}

TEST(compress_roundtrip_random) {
  rng_state = 1;
  static uint8_t row[2404];
  for (int k = 0; k < 1000; k++) {
    size_t n = 1 + rng() % 2404;
    for (size_t i = 0; i < n; i++)
      row[i] = (rng() % 100 < 70) ? 0 : (uint8_t)(1 + rng() % 255);
    if (!roundtrip(row, n))
      TEST_FAIL_("row %d (n=%zu) did not round-trip", k, n);
  }
}

TEST(compress_bound_worst_cases) {
  static uint8_t row[2404];
  // All literals.
  memset(row, 0xFF, sizeof row);
  ASSERT_TRUE(roundtrip(row, sizeof row));
  // Alternating x,0 (a control per non-zero byte).
  for (size_t i = 0; i < sizeof row; i++)
    row[i] = (i & 1) ? 0 : 0x44;
  ASSERT_TRUE(roundtrip(row, sizeof row));
  // x,0,0 repeating (a control per non-zero byte).
  for (size_t i = 0; i < sizeof row; i++)
    row[i] = (i % 3) ? 0 : 0x44;
  ASSERT_TRUE(roundtrip(row, sizeof row));
  // Every length 1..64 of all-ones.
  for (size_t n = 1; n <= 64; n++) {
    memset(row, 1, n);
    ASSERT_TRUE(roundtrip(row, n));
  }
}

TEST(decode_rejects_overrun) {
  const uint8_t p[] = {0xE0, 1, 2};
  uint8_t out[64];
  ASSERT_EQ_INT(hbpd_unpack_row(p, sizeof p, out, sizeof out), SIZE_MAX);
}

TEST(decode_rejects_row_wider_than_cap) {
  const uint8_t p[] = {0x1F, 0x21, 9};
  uint8_t out[16];
  ASSERT_EQ_INT(hbpd_unpack_row(p, sizeof p, out, sizeof out), SIZE_MAX);
  uint8_t big[64];
  ASSERT_EQ_INT(hbpd_unpack_row(p, sizeof p, big, sizeof big), 33);
}

// --- hbpd_parse on synthetic streams -------------------------------------

typedef struct {
  uint8_t d[20000];
  size_t n;
} buf_t;

static void put(buf_t *b, const void *p, size_t n) {
  memcpy(b->d + b->n, p, n);
  b->n += n;
}
static void put1(buf_t *b, uint8_t v) { b->d[b->n++] = v; }
static void put16(buf_t *b, unsigned v) {
  put1(b, (uint8_t)(v & 0xFF));
  put1(b, (uint8_t)(v >> 8));
}
static void putz(buf_t *b, size_t n) {
  memset(b->d + b->n, 0, n);
  b->n += n;
}
static const uint8_t ESC_BAR[] = {0x1B, 0x7C, 0x01, 0x00, 0x0C};
static const uint8_t ESC_AT[] = {0x1B, 0x40};

static void page_head(buf_t *b, bool duplex) {
  put(b, ESC_BAR, sizeof ESC_BAR);
  put(b, "R\x02\x01", 3);
  put(b, "I\x41", 2);
  put(b, "M\x08", 2);
  put(b, "D\x00", 2);
  put(b, "N\x04\x00", 3);
  put(b, "N\x05\x01", 3);
  put(b, "P\x80\x01\xD1", 4);
  put(b, "T\x03", 2);
  put(b, "s\x09", 2);
  put1(b, 'S');
  put16(b, 63);
  put16(b, 74);
  put16(b, 70);
  put16(b, (unsigned)(uint16_t)-12);
  if (duplex) {
    put(b, "2S\x02", 3);
    put(b, "2R\x01", 3);
  }
  put(b, "y\x00", 2);
  put(b, "US\x04\x00\x02\x01\x00\x51", 8);
  put(b, "Y\x00\x00", 3);
  put1(b, 'X');
  putz(b, 4610);
  put(b, "I\x41", 2);
}

// One page: F 16720, D FF, pass with 3 slots (G, Z, G), F 1000, F 2000, FF.
static void good_job(buf_t *b, bool duplex) {
  b->n = 0;
  putz(b, 4608);
  put(b, ESC_BAR, sizeof ESC_BAR);
  put(b, ESC_AT, sizeof ESC_AT);
  page_head(b, duplex);
  put1(b, 'F');
  put16(b, 16720);
  put(b, "D\xFF", 2);
  put(b, "iv", 2);
  put1(b, 'T');
  put16(b, 306);
  put1(b, 'G');
  put16(b, 2);
  put(b, "\x23\x05", 2);
  put1(b, 'Z');
  put1(b, 'G');
  put16(b, 1);
  put1(b, 0x04); // 4 zeros: same width as the first row
  put1(b, 'F');
  put16(b, 1000);
  put1(b, 'F');
  put16(b, 2000);
  put1(b, 0x0C);
}

static void end_job(buf_t *b) { put(b, ESC_AT, sizeof ESC_AT); }

TEST(parse_minimal_job) {
  static buf_t b;
  good_job(&b, false);
  end_job(&b);
  hbpd_job_t j;
  ASSERT_TRUE(hbpd_parse(b.d, b.n, &j));
  ASSERT_EQ_INT(j.num_pages, 1);
  hbpd_page_t *pg = &j.pages[0];
  ASSERT_EQ_INT(pg->h.s, 9);
  ASSERT_EQ_INT(pg->h.media, 1);
  ASSERT_EQ_INT(pg->h.thickness, 0);
  ASSERT_EQ_INT(pg->h.R[0], 2);
  ASSERT_EQ_INT(pg->h.R[1], 1);
  ASSERT_EQ_INT(pg->h.I, 0x41);
  ASSERT_EQ_INT(pg->h.P[2], 0xD1);
  ASSERT_EQ_INT(pg->h.US[3], 0x51);
  ASSERT_EQ_INT(pg->h.S[0], 63);
  ASSERT_EQ_INT(pg->h.S[3], -12);
  ASSERT_TRUE(!pg->h.bidir_off);
  ASSERT_TRUE(!pg->h.has_duplex);
  ASSERT_EQ_INT(pg->num_passes, 1);
  ASSERT_EQ_INT(pg->passes[0].feed_before, 16720);
  ASSERT_EQ_INT(pg->passes[0].D, 0xFF);
  ASSERT_EQ_INT(pg->passes[0].slots, 3);
  ASSERT_TRUE(pg->passes[0].rows[0] != NULL);
  ASSERT_EQ_INT(pg->passes[0].row_len[0], 2);
  ASSERT_TRUE(pg->passes[0].rows[1] == NULL);
  ASSERT_EQ_INT(pg->passes[0].row_len[2], 1);
  ASSERT_EQ_INT(pg->feed_total, 19720);
  hbpd_free(&j);
}

TEST(parse_duplex_header) {
  static buf_t b;
  good_job(&b, true);
  end_job(&b);
  hbpd_job_t j;
  ASSERT_TRUE(hbpd_parse(b.d, b.n, &j));
  ASSERT_TRUE(j.pages[0].h.has_duplex);
  ASSERT_EQ_INT(j.pages[0].h.dup_mode, 2);
  ASSERT_EQ_INT(j.pages[0].h.dup_side, 1);
  hbpd_free(&j);
}

TEST(parse_two_pages_and_blank_page) {
  static buf_t b;
  good_job(&b, false);
  page_head(&b, false); // blank page: feeds only
  put1(&b, 'F');
  put16(&b, 30000);
  put1(&b, 0x0C);
  end_job(&b);
  hbpd_job_t j;
  ASSERT_TRUE(hbpd_parse(b.d, b.n, &j));
  ASSERT_EQ_INT(j.num_pages, 2);
  ASSERT_EQ_INT(j.pages[1].num_passes, 0);
  ASSERT_EQ_INT(j.pages[1].feed_total, 30000);
  hbpd_free(&j);
}

// A job whose single pass holds one G row with the given payload, after
// the 4-byte row of good_job's form.
static void row_job(buf_t *b, const uint8_t *p, size_t n) {
  b->n = 0;
  putz(b, 4608);
  put(b, ESC_BAR, sizeof ESC_BAR);
  put(b, ESC_AT, sizeof ESC_AT);
  page_head(b, false);
  put1(b, 'F');
  put16(b, 16720);
  put(b, "iv", 2);
  put1(b, 'T');
  put16(b, 306);
  put1(b, 'G');
  put16(b, 2);
  put(b, "\x23\x05", 2);
  put1(b, 'G');
  put16(b, (unsigned)n);
  put(b, p, n);
  put1(b, 0x0C);
  end_job(b);
}

static const char *row_job_error(const uint8_t *p, size_t n) {
  static buf_t b;
  static hbpd_job_t j;
  row_job(&b, p, n);
  if (hbpd_parse(b.d, b.n, &j)) {
    hbpd_free(&j);
    return NULL;
  }
  return j.error;
}

TEST(parse_rejects_non_brother_rows) {
  const uint8_t ok[] = {0x21, 0x07, 0x02};        // 1 zero, 07, 2 zeros: width 4
  const uint8_t shorter[] = {0x21, 0x07};         // width 2
  const uint8_t ctl00[] = {0x00, 0x23, 0x05};     // 0x00 control
  const uint8_t z31lit[] = {0x3F, 0x05};          // literals after 31 zeros
  const uint8_t zlit[] = {0x40, 0x07, 0x00, 0x02}; // zero literal byte
  const char *e = row_job_error(ok, sizeof ok);
  if (e)
    TEST_FAIL_("ok row rejected: %s", e);
  ASSERT_TRUE(strstr(row_job_error(shorter, sizeof shorter), "width") != NULL);
  ASSERT_TRUE(strstr(row_job_error(ctl00, sizeof ctl00), "0x00") != NULL);
  ASSERT_TRUE(strstr(row_job_error(z31lit, sizeof z31lit), "0x3f") != NULL);
  ASSERT_TRUE(strstr(row_job_error(zlit, sizeof zlit), "zero literal") != NULL);
}

static bool parse_fails(buf_t *b) {
  hbpd_job_t j;
  bool ok = hbpd_parse(b->d, b->n, &j);
  if (ok)
    hbpd_free(&j);
  return !ok && j.error[0] != '\0';
}

TEST(parse_rejects_bad_framing) {
  static buf_t b;
  good_job(&b, false); // no trailing ESC@
  ASSERT_TRUE(parse_fails(&b));
  good_job(&b, false);
  end_job(&b);
  put1(&b, 0x00); // trailing garbage
  ASSERT_TRUE(parse_fails(&b));
  good_job(&b, false);
  end_job(&b);
  memmove(b.d, b.d + 1, --b.n); // 4607 leading NULs
  ASSERT_TRUE(parse_fails(&b));
  b.n = 0; // no pages
  putz(&b, 4608);
  put(&b, ESC_BAR, sizeof ESC_BAR);
  put(&b, ESC_AT, sizeof ESC_AT);
  end_job(&b);
  ASSERT_TRUE(parse_fails(&b));
}

TEST(parse_rejects_row_before_pass) {
  static buf_t b;
  b.n = 0;
  putz(&b, 4608);
  put(&b, ESC_BAR, sizeof ESC_BAR);
  put(&b, ESC_AT, sizeof ESC_AT);
  page_head(&b, false);
  put1(&b, 'F');
  put16(&b, 100);
  put1(&b, 'G');
  put16(&b, 2);
  put(&b, "\x23\x05", 2);
  put1(&b, 0x0C);
  end_job(&b);
  ASSERT_TRUE(parse_fails(&b));
}

TEST(parse_rejects_g_overrun) {
  static buf_t b;
  good_job(&b, false);
  // Cut the stream inside the first G payload and claim a huge length.
  b.n -= 17; // back to the first 'G'
  put1(&b, 'G');
  put16(&b, 500);
  put1(&b, 0x21);
  ASSERT_TRUE(parse_fails(&b));
}

TEST(parse_rejects_literal_overrun_in_g) {
  static buf_t b;
  good_job(&b, false);
  b.n -= 17;
  put1(&b, 'G');
  put16(&b, 2);
  put(&b, "\xE0\x05", 2); // 7 literals claimed, 1 present
  put1(&b, 0x0C);
  end_job(&b);
  ASSERT_TRUE(parse_fails(&b));
}

TEST(parse_rejects_unknown_byte) {
  static buf_t b;
  good_job(&b, false);
  b.d[b.n - 1] = 'Q'; // in place of FF
  put1(&b, 0x0C);
  end_job(&b);
  ASSERT_TRUE(parse_fails(&b));
  good_job(&b, false); // unknown header byte: replace 'y' with 'q'
  for (size_t i = 4608; i < b.n; i++)
    if (b.d[i] == 'y' && b.d[i + 1] == 0) {
      b.d[i] = 'q';
      break;
    }
  end_job(&b);
  ASSERT_TRUE(parse_fails(&b));
}

TEST(parse_rejects_pass_without_feed) {
  static buf_t b;
  b.n = 0;
  putz(&b, 4608);
  put(&b, ESC_BAR, sizeof ESC_BAR);
  put(&b, ESC_AT, sizeof ESC_AT);
  page_head(&b, false);
  put(&b, "iv", 2);
  put1(&b, 'T');
  put16(&b, 306);
  put1(&b, 'Z');
  put1(&b, 0x0C);
  end_job(&b);
  ASSERT_TRUE(parse_fails(&b));
}

TEST(parse_rejects_mismatched_mode) {
  static buf_t b;
  good_job(&b, false);
  // Second I (after the 4610 NULs) says mono.
  for (size_t i = b.n; i-- > 4608;)
    if (b.d[i] == 'I' && b.d[i + 1] == 0x41 && b.d[i - 1] == 0) {
      b.d[i + 1] = 0x40;
      break;
    }
  end_job(&b);
  ASSERT_TRUE(parse_fails(&b));
}

TEST(parse_rejects_truncation_everywhere) {
  static buf_t b;
  good_job(&b, true);
  end_job(&b);
  size_t full = b.n;
  for (size_t cut = 0; cut < full; cut++) {
    hbpd_job_t j;
    if (hbpd_parse(b.d, cut, &j)) {
      hbpd_free(&j);
      TEST_FAIL_("truncated stream (%zu of %zu bytes) accepted", cut, full);
    }
  }
}

// What Brother's Windows driver sends differently from its Linux filter:
// two NULs after X, one I per band, t before the form feed of every page but
// the last, no form feed on the last copy, and s ff + u16 for custom paper.
static void windows_head(buf_t *b, unsigned nuls) {
  put(b, ESC_BAR, sizeof ESC_BAR);
  put(b, "R\x02\x01", 3);
  put(b, "I\x41", 2);
  put(b, "T\x01", 2);
  put(b, "s\xFF\x62\x01", 4);
  put1(b, 'S');
  put16(b, 68);
  put16(b, 72);
  put16(b, 68);
  put16(b, 72);
  put1(b, 'X');
  putz(b, nuls);
}

static void windows_page(buf_t *b, bool more) {
  windows_head(b, 2);
  put(b, "I\x41I\x41", 4);
  put1(b, 'F');
  put16(b, 16720);
  put(b, "D\x00ivT", 5);
  put16(b, 306);
  put(b, "G\x02\x00\x23\x05Z", 6);
  put(b, "I\x41", 2);
  if (more)
    put(b, "t\x0C", 2);
}

static void windows_job(buf_t *b) {
  b->n = 0;
  putz(b, 4608);
  put(b, ESC_BAR, sizeof ESC_BAR);
  put(b, ESC_AT, sizeof ESC_AT);
  windows_page(b, true);
  windows_page(b, false);
  end_job(b);
}

TEST(parse_windows_job) {
  static buf_t b;
  windows_job(&b);
  hbpd_job_t j;
  if (!hbpd_parse(b.d, b.n, &j))
    TEST_FAIL_("%s", j.error);
  ASSERT_EQ_INT(j.num_pages, 2);
  ASSERT_EQ_INT(j.pages[0].padding, 2);
  ASSERT_EQ_INT(j.pages[0].h.s, 0xFF);
  ASSERT_EQ_INT(j.pages[0].h.custom_width, 354);
  ASSERT_EQ_INT(j.pages[0].h.S[0], 68);
  ASSERT_EQ_INT(j.pages[0].h.S[3], 72);
  ASSERT_EQ_INT(j.pages[0].num_bands, 3);
  ASSERT_EQ_INT(j.pages[0].passes[0].bands_before, 2);
  ASSERT_EQ_INT(j.pages[0].passes[0].slots, 2);
  ASSERT_TRUE(j.pages[0].more_pages);
  ASSERT_TRUE(j.pages[0].form_feed);
  ASSERT_TRUE(!j.pages[1].more_pages);
  ASSERT_TRUE(!j.pages[1].form_feed);
  hbpd_free(&j);
}

TEST(parse_rejects_bad_windows_framing) {
  static buf_t b;
  b.n = 0;
  putz(&b, 4608);
  put(&b, ESC_BAR, sizeof ESC_BAR);
  put(&b, ESC_AT, sizeof ESC_AT);
  size_t start = b.n;
  windows_head(&b, 3); // neither driver's padding
  put(&b, "I\x41\x0C", 3);
  end_job(&b);
  ASSERT_TRUE(parse_fails(&b));
  b.n = start;
  windows_head(&b, 2);
  put(&b, "I\x41tt\x0C", 5); // two marks
  end_job(&b);
  ASSERT_TRUE(parse_fails(&b));
  b.n = start;
  windows_head(&b, 2);
  put(&b, "I\x41", 2); // a page without a form feed that is not the last
  windows_head(&b, 2);
  put(&b, "I\x41\x0C", 3);
  end_job(&b);
  ASSERT_TRUE(parse_fails(&b));
  b.n = start; // the Windows user name must never come from us
  windows_head(&b, 2);
  put(&b, "I\x41\x0C", 3);
  end_job(&b);
  memmove(b.d + start + 9, b.d + start + 5, b.n - start - 5);
  memcpy(b.d + start + 5, "4Ya", 4);
  b.n += 4;
  ASSERT_TRUE(parse_fails(&b));
}

// --- Brother captures (skipped when fixtures/private is absent) ----------

static uint8_t *slurp(const char *path, size_t *n) {
  FILE *f = fopen(path, "rb");
  if (!f)
    return NULL;
  fseek(f, 0, SEEK_END);
  long sz = ftell(f);
  fseek(f, 0, SEEK_SET);
  uint8_t *d = malloc(sz > 0 ? (size_t)sz : 1);
  *n = fread(d, 1, (size_t)sz, f);
  fclose(f);
  return d;
}

// Every capture parses, and our encoder turns every decoded G row back into
// Brother's exact payload bytes.
TEST(fixtures_parse_and_reencode) {
  DIR *dir = opendir(BRJ_FIXTURES_DIR "/hbp");
  if (!dir) {
    printf("skip fixtures_parse_and_reencode: no %s/hbp\n", BRJ_FIXTURES_DIR);
    return;
  }
  static uint8_t row[8192], enc_buf[8192 + 8192 / 7 + 2];
  int files = 0;
  long rows = 0;
  struct dirent *e;
  while ((e = readdir(dir))) {
    size_t L = strlen(e->d_name);
    if (L < 5 || strcmp(e->d_name + L - 4, ".hbp") != 0)
      continue;
    char path[1024];
    snprintf(path, sizeof path, "%s/hbp/%s", BRJ_FIXTURES_DIR, e->d_name);
    size_t n;
    uint8_t *d = slurp(path, &n);
    hbpd_job_t j;
    if (!d || !hbpd_parse(d, n, &j)) {
      closedir(dir);
      TEST_FAIL_("%s: %s", e->d_name, d ? j.error : "unreadable");
    }
    files++;
    for (size_t p = 0; p < j.num_pages; p++)
      for (size_t q = 0; q < j.pages[p].num_passes; q++) {
        hbpd_pass_t *ps = &j.pages[p].passes[q];
        for (unsigned s = 0; s < ps->slots; s++) {
          if (!ps->rows[s])
            continue;
          memset(row, 0, sizeof row);
          size_t w = hbpd_unpack_row(ps->rows[s], ps->row_len[s], row, sizeof row);
          if (w == SIZE_MAX) {
            closedir(dir);
            TEST_FAIL_("%s: bad row", e->d_name);
          }
          size_t len = brj_hbp_compress_row(row, w, enc_buf);
          size_t nz = 0;
          while (nz < w && row[nz] == 0)
            nz++;
          if (nz == w && len == 0) { // Brother sends some blank rows as G zeros; we send Z
            rows++;
            continue;
          }
          if (len > brj_hbp_compress_bound(w) || len != ps->row_len[s] ||
              memcmp(enc_buf, ps->rows[s], len) != 0) {
            closedir(dir);
            TEST_FAIL_("%s: page %zu pass %zu slot %u: not Brother's bytes (ours %zu, "
                       "Brother %zu)", e->d_name, p + 1, q + 1, s, len, ps->row_len[s]);
          }
          rows++;
        }
      }
    hbpd_free(&j);
    free(d);
  }
  closedir(dir);
  printf("  %d captures, %ld rows re-encoded\n", files, rows);
  ASSERT_TRUE(files > 0);
}

RUN_TESTS()
