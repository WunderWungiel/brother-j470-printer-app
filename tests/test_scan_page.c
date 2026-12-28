// SPDX-License-Identifier: GPL-3.0-or-later
// Page assembly and decoding: PackBits, RLENGTH rows, JPEG pages (scan.md §4).
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <jpeglib.h>

#include "brj.h"
#include "scan_util.h"
#include "test.h"

// --- helpers ---

// Collects every row into one buffer.
typedef struct {
  uint8_t *buf;
  size_t row_bytes, rows, cap;
} collect_t;

static bool collect(void *ctx, const uint8_t *row) {
  collect_t *c = ctx;
  if (c->rows >= c->cap)
    return false;
  memcpy(c->buf + c->rows * c->row_bytes, row, c->row_bytes);
  c->rows++;
  return true;
}

static bool all_bytes(const uint8_t *p, size_t n, uint8_t v) {
  for (size_t i = 0; i < n; i++)
    if (p[i] != v)
      return false;
  return true;
}

static brj_scan_px_area_t area(int w, int h) { return (brj_scan_px_area_t){0, 0, w, h}; }

// --- PackBits ---

TEST(packbits_cases) {
  uint8_t out[16];
  static const uint8_t lit[] = {0x02, 'A', 'B', 'C'};
  ASSERT_EQ_INT(brj_packbits_decode(lit, sizeof lit, out, sizeof out), 3);
  ASSERT_TRUE(memcmp(out, "ABC", 3) == 0);
  static const uint8_t rep[] = {0xfd, 'Z'};
  ASSERT_EQ_INT(brj_packbits_decode(rep, sizeof rep, out, sizeof out), 4);
  ASSERT_TRUE(memcmp(out, "ZZZZ", 4) == 0);
  static const uint8_t nop[] = {0x80, 0x01, 'A', 'B'};
  ASSERT_EQ_INT(brj_packbits_decode(nop, sizeof nop, out, sizeof out), 2);
  ASSERT_TRUE(memcmp(out, "AB", 2) == 0);
  // capped
  memset(out, 0, sizeof out);
  ASSERT_EQ_INT(brj_packbits_decode(rep, sizeof rep, out, 3), 3);
  ASSERT_EQ_INT(out[3], 0);
  ASSERT_EQ_INT(brj_packbits_decode(lit, sizeof lit, out, 2), 2);
  // truncated input: what is there is used, no read past n
  ASSERT_EQ_INT(brj_packbits_decode(lit, 3, out, sizeof out), 2);
  ASSERT_EQ_INT(brj_packbits_decode(rep, 1, out, sizeof out), 0);
}

// --- RLENGTH ---

static const uint8_t grey_rows[4][8] = {
    {1, 1, 1, 1, 1, 1, 1, 1},
    {0, 10, 20, 30, 40, 50, 60, 70},
    {9, 9, 9, 9, 200, 200, 200, 200},
    {255, 254, 253, 252, 251, 250, 249, 248},
};

static void add_grey_rows(brj_scan_page_t *pg) {
  static const uint8_t r0[] = {0xf9, 1};                 // 8 × 1
  static const uint8_t r2[] = {0xfd, 9, 0xfd, 200};      // 4 × 9, 4 × 200
  ASSERT_TRUE(add_row(pg, true, r0, sizeof r0));
  ASSERT_TRUE(add_row(pg, false, grey_rows[1], 8));
  ASSERT_TRUE(add_row(pg, true, r2, sizeof r2));
  ASSERT_TRUE(add_row(pg, false, grey_rows[3], 8));
}

TEST(page_rlength_grey) {
  brj_scan_px_area_t a = area(8, 4);
  brj_scan_page_t *pg = brj_scan_page_new(1, BRJ_SCAN_GRAY, 300, &a, false);
  ASSERT_TRUE(pg);
  add_grey_rows(pg);
  ASSERT_TRUE(brj_scan_page_finish(pg));
  ASSERT_EQ_INT(pg->row_bytes, 8);
  ASSERT_EQ_INT(pg->rows_sent, 4);
  ASSERT_EQ_INT(pg->height, 4);
  uint8_t buf[4 * 8];
  collect_t c = {buf, 8, 0, 4};
  char err[128] = "";
  ASSERT_TRUE(brj_scan_page_rows(pg, collect, &c, err, sizeof err));
  ASSERT_EQ_INT(c.rows, 4);
  ASSERT_TRUE(memcmp(buf, grey_rows, sizeof buf) == 0);
  brj_scan_page_free(pg);
}

TEST(page_rlength_short_padded) {
  brj_scan_px_area_t a = area(8, 6);
  brj_scan_page_t *pg = brj_scan_page_new(1, BRJ_SCAN_GRAY, 300, &a, false);
  ASSERT_TRUE(pg);
  add_grey_rows(pg);
  ASSERT_TRUE(brj_scan_page_finish(pg));
  ASSERT_EQ_INT(pg->rows_sent, 4);
  ASSERT_EQ_INT(pg->height, 6);
  uint8_t buf[6 * 8];
  collect_t c = {buf, 8, 0, 6};
  char err[128] = "";
  ASSERT_TRUE(brj_scan_page_rows(pg, collect, &c, err, sizeof err));
  ASSERT_EQ_INT(c.rows, 6);
  ASSERT_TRUE(memcmp(buf, grey_rows, 4 * 8) == 0);
  ASSERT_TRUE(all_bytes(buf + 4 * 8, 2 * 8, 0xff));
  brj_scan_page_free(pg);
}

TEST(page_rlength_adf_cropped) {
  brj_scan_px_area_t a = area(8, 6);
  brj_scan_page_t *pg = brj_scan_page_new(2, BRJ_SCAN_GRAY, 300, &a, true);
  ASSERT_TRUE(pg);
  add_grey_rows(pg);
  ASSERT_TRUE(brj_scan_page_finish(pg));
  ASSERT_EQ_INT(pg->rows_sent, 4);
  ASSERT_EQ_INT(pg->height, 4);
  uint8_t buf[6 * 8];
  collect_t c = {buf, 8, 0, 6};
  char err[128] = "";
  ASSERT_TRUE(brj_scan_page_rows(pg, collect, &c, err, sizeof err));
  ASSERT_EQ_INT(c.rows, 4);
  ASSERT_TRUE(memcmp(buf, grey_rows, 4 * 8) == 0);
  brj_scan_page_free(pg);
}

TEST(page_rlength_row_lengths) {
  // A short decoded row is padded white, a long one is cut.
  brj_scan_px_area_t a = area(8, 2);
  brj_scan_page_t *pg = brj_scan_page_new(1, BRJ_SCAN_GRAY, 300, &a, false);
  ASSERT_TRUE(pg);
  static const uint8_t shrt[] = {0x01, 5, 6};
  static const uint8_t lng[] = {0xf5, 7}; // 12 × 7
  ASSERT_TRUE(add_row(pg, true, shrt, sizeof shrt));
  ASSERT_TRUE(add_row(pg, true, lng, sizeof lng));
  ASSERT_TRUE(brj_scan_page_finish(pg));
  uint8_t buf[2 * 8];
  collect_t c = {buf, 8, 0, 2};
  char err[128] = "";
  ASSERT_TRUE(brj_scan_page_rows(pg, collect, &c, err, sizeof err));
  static const uint8_t want[16] = {5, 6, 255, 255, 255, 255, 255, 255, 7, 7, 7, 7, 7, 7, 7, 7};
  ASSERT_TRUE(memcmp(buf, want, sizeof want) == 0);
  brj_scan_page_free(pg);
}

TEST(page_lineart_rows) {
  brj_scan_px_area_t a = area(10, 3);
  brj_scan_page_t *pg = brj_scan_page_new(1, BRJ_SCAN_LINEART, 300, &a, false);
  ASSERT_TRUE(pg);
  ASSERT_EQ_INT(pg->row_bytes, 2);
  static const uint8_t r0[] = {0xf0, 0xc0};
  ASSERT_TRUE(add_row(pg, false, r0, sizeof r0));
  ASSERT_TRUE(brj_scan_page_finish(pg));
  ASSERT_EQ_INT(pg->height, 3);
  uint8_t buf[3 * 2];
  collect_t c = {buf, 2, 0, 3};
  char err[128] = "";
  ASSERT_TRUE(brj_scan_page_rows(pg, collect, &c, err, sizeof err));
  static const uint8_t want[6] = {0xf0, 0xc0, 0, 0, 0, 0};
  ASSERT_TRUE(memcmp(buf, want, sizeof want) == 0);
  brj_scan_page_free(pg);
}

TEST(page_stop_on_callback_false) {
  brj_scan_px_area_t a = area(8, 4);
  brj_scan_page_t *pg = brj_scan_page_new(1, BRJ_SCAN_GRAY, 300, &a, false);
  ASSERT_TRUE(pg);
  add_grey_rows(pg);
  ASSERT_TRUE(brj_scan_page_finish(pg));
  uint8_t buf[2 * 8];
  collect_t c = {buf, 8, 0, 2}; // refuses the third row
  char err[128] = "";
  ASSERT_TRUE(!brj_scan_page_rows(pg, collect, &c, err, sizeof err));
  ASSERT_EQ_INT(c.rows, 2);
  brj_scan_page_free(pg);
}

// --- JPEG ---

// libjpeg's own decode of buf, rows [0, h).
static uint8_t *ref_decode(const uint8_t *buf, size_t len, unsigned w, unsigned h) {
  struct jpeg_decompress_struct di;
  struct jpeg_error_mgr jerr;
  di.err = jpeg_std_error(&jerr);
  jpeg_create_decompress(&di);
  jpeg_mem_src(&di, buf, len);
  jpeg_read_header(&di, TRUE);
  di.out_color_space = JCS_RGB;
  jpeg_start_decompress(&di);
  uint8_t *out = malloc((size_t)w * 3 * h);
  while (di.output_scanline < h) {
    JSAMPROW rp = out + (size_t)di.output_scanline * w * 3;
    jpeg_read_scanlines(&di, &rp, 1);
  }
  jpeg_finish_decompress(&di);
  jpeg_destroy_decompress(&di);
  return out;
}

TEST(page_jpeg_intact) {
  size_t len;
  uint8_t *j = make_jpeg(64, 48, &len);
  brj_scan_px_area_t a = area(64, 48);
  brj_scan_page_t *pg = brj_scan_page_new(1, BRJ_SCAN_COLOR, 300, &a, false);
  ASSERT_TRUE(pg);
  ASSERT_TRUE(feed_jpeg(pg, j, len, 300, 48));
  ASSERT_TRUE(brj_scan_page_finish(pg));
  ASSERT_TRUE(pg->jpeg_intact);
  ASSERT_EQ_INT(pg->jpeg_len, len);
  ASSERT_TRUE(memcmp(pg->jpeg, j, len) == 0);
  ASSERT_EQ_INT(pg->row_bytes, 64 * 3);
  ASSERT_EQ_INT(pg->height, 48);
  uint8_t *ref = ref_decode(j, len, 64, 48);
  uint8_t *buf = malloc(64 * 3 * 48);
  collect_t c = {buf, 64 * 3, 0, 48};
  char err[128] = "";
  ASSERT_TRUE(brj_scan_page_rows(pg, collect, &c, err, sizeof err));
  ASSERT_EQ_INT(c.rows, 48);
  ASSERT_TRUE(memcmp(buf, ref, 64 * 3 * 48) == 0);
  free(buf);
  free(ref);
  free(j);
  brj_scan_page_free(pg);
}

static void jpeg_short(bool adf) {
  size_t len;
  uint8_t *j = make_jpeg(64, 48, &len);
  brj_scan_px_area_t a = area(64, 48);
  brj_scan_page_t *pg = brj_scan_page_new(1, BRJ_SCAN_COLOR, 300, &a, adf);
  ASSERT_TRUE(pg);
  ASSERT_TRUE(feed_jpeg(pg, j, len, 300, 40));
  ASSERT_TRUE(brj_scan_page_finish(pg));
  ASSERT_TRUE(!pg->jpeg_intact);
  ASSERT_EQ_INT(pg->rows_sent, 40);
  ASSERT_EQ_INT(pg->height, adf ? 40 : 48);
  uint8_t *ref = ref_decode(j, len, 64, 48);
  uint8_t *buf = malloc(64 * 3 * 48);
  collect_t c = {buf, 64 * 3, 0, 48};
  char err[128] = "";
  ASSERT_TRUE(brj_scan_page_rows(pg, collect, &c, err, sizeof err));
  ASSERT_EQ_INT(c.rows, adf ? 40 : 48);
  ASSERT_TRUE(memcmp(buf, ref, 64 * 3 * 40) == 0);
  if (!adf)
    ASSERT_TRUE(all_bytes(buf + 64 * 3 * 40, 64 * 3 * 8, 0xff));
  free(buf);
  free(ref);
  free(j);
  brj_scan_page_free(pg);
}

TEST(page_jpeg_short_flatbed_padded) { jpeg_short(false); }
TEST(page_jpeg_adf_cropped) { jpeg_short(true); }

TEST(page_jpeg_corrupt) {
  size_t len;
  uint8_t *j = make_jpeg(64, 48, &len);
  // Bytes 150-400 hold the SOF and the first Huffman tables. Zeroing only
  // the tables (200-400) is not an error for libjpeg-turbo: it skips the
  // bytes with a warning and falls back to its standard tables.
  ASSERT_TRUE(len > 400);
  memset(j + 150, 0, 251);
  brj_scan_px_area_t a = area(64, 48);
  brj_scan_page_t *pg = brj_scan_page_new(1, BRJ_SCAN_COLOR, 300, &a, false);
  ASSERT_TRUE(pg);
  ASSERT_TRUE(feed_jpeg(pg, j, len, 300, 48));
  ASSERT_TRUE(!brj_scan_page_finish(pg));
  uint8_t *buf = malloc(64 * 3 * 48);
  collect_t c = {buf, 64 * 3, 0, 48};
  char err[128] = "";
  ASSERT_TRUE(!brj_scan_page_rows(pg, collect, &c, err, sizeof err));
  ASSERT_TRUE(err[0] != '\0');
  free(buf);
  free(j);
  brj_scan_page_free(pg);
}

// A header and EOI around truncated entropy data: the stream must not be
// delivered as if it held every requested row.
static uint8_t *jpeg_cut_eoi(const uint8_t *j, size_t cut, size_t *out_len) {
  uint8_t *t = malloc(cut + 2);
  memcpy(t, j, cut);
  t[cut] = 0xff;
  t[cut + 1] = 0xd9;
  *out_len = cut + 2;
  return t;
}

static size_t jpeg_sos_end(const uint8_t *j, size_t len) {
  for (size_t i = 0; i + 1 < len; i++)
    if (j[i] == 0xff && j[i + 1] == 0xda)
      return i + 2;
  return 0;
}

TEST(page_jpeg_missing_eoi_fails) {
  size_t len;
  uint8_t *j = make_jpeg(64, 48, &len);
  brj_scan_px_area_t a = area(64, 48);
  brj_scan_page_t *pg = brj_scan_page_new(1, BRJ_SCAN_COLOR, 300, &a, false);
  ASSERT_TRUE(pg);
  ASSERT_TRUE(feed_jpeg(pg, j, len - 2, 300, 48));
  ASSERT_TRUE(!brj_scan_page_finish(pg));
  ASSERT_TRUE(!pg->jpeg_intact);
  free(j);
  brj_scan_page_free(pg);
}

TEST(page_jpeg_no_payload_fails) {
  brj_scan_px_area_t a = area(64, 48);
  brj_scan_page_t *pg = brj_scan_page_new(1, BRJ_SCAN_COLOR, 300, &a, false);
  ASSERT_TRUE(pg);
  ASSERT_TRUE(!brj_scan_page_finish(pg));
  ASSERT_TRUE(!pg->jpeg_intact);
  ASSERT_EQ_INT(pg->jpeg_len, 0);
  brj_scan_page_free(pg);
}

TEST(page_jpeg_bad_header_fails) {
  static const uint8_t junk[] = {'n', 'o', 't', ' ', 'j', 'p', 'e', 'g'};
  brj_scan_px_area_t a = area(64, 48);
  brj_scan_page_t *pg = brj_scan_page_new(1, BRJ_SCAN_COLOR, 300, &a, false);
  ASSERT_TRUE(pg);
  ASSERT_TRUE(feed_jpeg(pg, junk, sizeof junk, 300, 48));
  ASSERT_TRUE(!brj_scan_page_finish(pg));
  ASSERT_TRUE(!pg->jpeg_intact);
  brj_scan_page_free(pg);
}

TEST(page_jpeg_truncated_entropy_claims_all_fails) {
  size_t len;
  uint8_t *j = make_jpeg(64, 48, &len);
  size_t sos = jpeg_sos_end(j, len);
  ASSERT_TRUE(sos > 0 && sos < len);
  size_t cut = sos + (len - sos) / 2;
  uint8_t *t = jpeg_cut_eoi(j, cut, &len);
  brj_scan_px_area_t a = area(64, 48);
  brj_scan_page_t *pg = brj_scan_page_new(1, BRJ_SCAN_COLOR, 300, &a, false);
  ASSERT_TRUE(pg);
  ASSERT_TRUE(feed_jpeg(pg, t, len, 300, 48));
  ASSERT_TRUE(!brj_scan_page_finish(pg));
  ASSERT_TRUE(!pg->jpeg_intact);
  free(t);
  free(j);
  brj_scan_page_free(pg);
}

// The observed ADF shape: entropy stops early, a valid EOI remains, and the
// device's row counter is below the requested height. Keep the crop and rows.
TEST(page_jpeg_adf_entropy_short_ok) {
  size_t len;
  uint8_t *j = make_jpeg(64, 48, &len);
  uint8_t *t = jpeg_cut_eoi(j, len - 16, &len);
  brj_scan_px_area_t a = area(64, 48);
  brj_scan_page_t *pg = brj_scan_page_new(1, BRJ_SCAN_COLOR, 300, &a, true);
  ASSERT_TRUE(pg);
  ASSERT_TRUE(feed_jpeg(pg, t, len, 300, 40));
  ASSERT_TRUE(brj_scan_page_finish(pg));
  ASSERT_TRUE(!pg->jpeg_intact);
  ASSERT_EQ_INT(pg->rows_sent, 40);
  ASSERT_EQ_INT(pg->height, 40);
  uint8_t *buf = malloc(64 * 3 * 40);
  collect_t c = {buf, 64 * 3, 0, 40};
  char err[128] = "";
  ASSERT_TRUE(brj_scan_page_rows(pg, collect, &c, err, sizeof err));
  ASSERT_EQ_INT(c.rows, 40);
  free(buf);
  free(t);
  free(j);
  brj_scan_page_free(pg);
}

// A stream that warned about something other than the terminal short-image
// warning must be rejected even when the premature-end warning comes last
// and a valid EOI closes the page. The stuffed FF 00 bytes decode to
// one-bits, so libjpeg warns about bad Huffman codes inside the delivered
// rows before the cut entropy ends in the tolerated terminal warning.
TEST(page_jpeg_adf_earlier_warning_fails) {
  size_t len;
  uint8_t *j = make_jpeg(64, 48, &len);
  uint8_t *t = jpeg_cut_eoi(j, len - 16, &len);
  size_t sos = jpeg_sos_end(t, len);
  // SOS body: Ls(2) Ns(1) specs(2*Ns) Ss Se AhAl(3); entropy data follows.
  size_t ins = sos + 6 + 2 * t[sos + 2] + 8;
  ASSERT_TRUE(sos > 0 && ins + 8 < len);
  static const uint8_t stuff[] = {0xff, 0x00, 0xff, 0x00, 0xff, 0x00, 0xff, 0x00};
  uint8_t *f = malloc(len + sizeof stuff);
  ASSERT_TRUE(f);
  memcpy(f, t, ins);
  memcpy(f + ins, stuff, sizeof stuff);
  memcpy(f + ins + sizeof stuff, t + ins, len - ins);
  brj_scan_px_area_t a = area(64, 48);
  brj_scan_page_t *pg = brj_scan_page_new(1, BRJ_SCAN_COLOR, 300, &a, true);
  ASSERT_TRUE(pg);
  ASSERT_TRUE(feed_jpeg(pg, f, len + sizeof stuff, 300, 40));
  ASSERT_TRUE(!brj_scan_page_finish(pg));
  ASSERT_TRUE(!pg->jpeg_intact);
  free(f);
  free(t);
  free(j);
  brj_scan_page_free(pg);
}

TEST(page_jpeg_width_mismatch) {
  size_t len;
  uint8_t *j = make_jpeg(64, 48, &len);
  brj_scan_px_area_t a = area(80, 48);
  brj_scan_page_t *pg = brj_scan_page_new(1, BRJ_SCAN_COLOR, 300, &a, false);
  ASSERT_TRUE(pg);
  ASSERT_TRUE(feed_jpeg(pg, j, len, 300, 48));
  ASSERT_TRUE(!brj_scan_page_finish(pg));
  ASSERT_TRUE(!pg->jpeg_intact);
  uint8_t *buf = malloc(80 * 3 * 48);
  collect_t c = {buf, 80 * 3, 0, 48};
  char err[128] = "";
  ASSERT_TRUE(!brj_scan_page_rows(pg, collect, &c, err, sizeof err));
  ASSERT_TRUE(err[0] != '\0');
  ASSERT_EQ_INT(c.rows, 0);
  free(buf);
  free(j);
  brj_scan_page_free(pg);
}

// A device that streams without ending the page must not grow memory without
// bound: rows past the requested height, or JPEG bytes past the raw page size
// plus 1 MiB, are refused.
TEST(page_store_bounded) {
  brj_scan_px_area_t a = area(8, 4);
  brj_scan_page_t *pg = brj_scan_page_new(1, BRJ_SCAN_GRAY, 300, &a, false);
  ASSERT_TRUE(pg);
  uint8_t row[8] = {0};
  brj_scan_chunk_t c = {BRJ_CHUNK_RAW_ROW, 0x40, 1, 0, row, sizeof row, 12 + sizeof row};
  for (int i = 0; i < 4; i++)
    ASSERT_TRUE(brj_scan_page_add(pg, &c));
  ASSERT_TRUE(!brj_scan_page_add(pg, &c));
  brj_scan_page_free(pg);

  a = area(16, 16); // raw 768 bytes: cap 768 + 1 MiB
  pg = brj_scan_page_new(1, BRJ_SCAN_COLOR, 300, &a, false);
  ASSERT_TRUE(pg);
  static uint8_t blob[65524];
  brj_scan_chunk_t j = {BRJ_CHUNK_JPEG, 0x64, 1, 0, blob, sizeof blob, 12 + sizeof blob};
  size_t total = 0;
  bool ok = true;
  while (ok && total < 4u << 20) {
    ok = brj_scan_page_add(pg, &j);
    if (ok)
      total += sizeof blob;
  }
  ASSERT_TRUE(!ok);
  ASSERT_TRUE(total <= 768 + (1u << 20));
  ASSERT_TRUE(total + sizeof blob > 768 + (1u << 20));
  brj_scan_page_free(pg);
}

TEST(page_wrong_chunk_kind) {
  brj_scan_px_area_t a = area(8, 4);
  brj_scan_page_t *pg = brj_scan_page_new(1, BRJ_SCAN_COLOR, 300, &a, false);
  ASSERT_TRUE(pg);
  static const uint8_t r[] = {0x00, 1};
  ASSERT_TRUE(!add_row(pg, true, r, sizeof r));
  brj_scan_page_free(pg);
  pg = brj_scan_page_new(1, BRJ_SCAN_GRAY, 300, &a, false);
  ASSERT_TRUE(pg);
  brj_scan_chunk_t c = {.kind = BRJ_CHUNK_JPEG, .id = 0x64, .page = 1, .payload = r, .len = 2};
  ASSERT_TRUE(!brj_scan_page_add(pg, &c));
  // page number mismatch
  brj_scan_chunk_t w = {.kind = BRJ_CHUNK_ROW, .id = 0x42, .page = 2, .payload = r, .len = 2};
  ASSERT_TRUE(!brj_scan_page_add(pg, &w));
  brj_scan_page_free(pg);
}

// --- the Windows profiles: image placed on a white page (scan.md §9) ---

TEST(page_layout_places_grey) {
  // 16 px wide on the wire, 10 used, 2 columns and 1 row of margin.
  brj_scan_layout_t l = {.a = {0, 0, 16, 3}, .width = 13, .height = 6, .left = 2, .top = 1,
                         .used = 10};
  uint8_t tone[256];
  for (int i = 0; i < 256; i++)
    tone[i] = (uint8_t)(i + 1);
  brj_scan_page_t *pg = brj_scan_page_new_layout(1, BRJ_SCAN_GRAY, 300, &l, tone, true);
  ASSERT_TRUE(pg);
  static const uint8_t r1[] = {0xf1, 7}, r2[] = {0xfd, 9}; // 16 sevens; a short row of 4
  ASSERT_TRUE(add_row(pg, true, r1, sizeof r1));
  ASSERT_TRUE(add_row(pg, true, r2, sizeof r2));
  ASSERT_TRUE(brj_scan_page_finish(pg));
  ASSERT_EQ_INT(pg->width, 13);
  ASSERT_EQ_INT(pg->height, 6); // not cropped, although it comes from the feeder
  uint8_t buf[13 * 6];
  collect_t c = {buf, pg->row_bytes, 0, 6};
  char err[64];
  ASSERT_TRUE(brj_scan_page_rows(pg, collect, &c, err, sizeof err));
  ASSERT_EQ_INT(c.rows, 6);
  ASSERT_TRUE(all_bytes(buf, 13 + 2, 0xff));      // top row, left margin
  ASSERT_TRUE(all_bytes(buf + 15, 10, 8));        // adjusted
  ASSERT_TRUE(all_bytes(buf + 25, 1 + 2, 0xff));  // the extra columns are dropped
  ASSERT_TRUE(all_bytes(buf + 28, 4, 10));
  ASSERT_TRUE(all_bytes(buf + 32, 13 * 6 - 32, 0xff)); // white is not adjusted
  brj_scan_page_free(pg);
}

TEST(page_layout_places_lineart) {
  brj_scan_layout_t l = {.a = {0, 0, 16, 1}, .width = 21, .height = 1, .left = 8, .used = 11};
  brj_scan_page_t *pg = brj_scan_page_new_layout(1, BRJ_SCAN_LINEART, 300, &l, NULL, false);
  ASSERT_TRUE(pg);
  static const uint8_t r[] = {0xff, 0xff};
  ASSERT_TRUE(add_row(pg, false, r, sizeof r));
  ASSERT_TRUE(brj_scan_page_finish(pg));
  uint8_t buf[3];
  collect_t c = {buf, pg->row_bytes, 0, 1};
  char err[64];
  ASSERT_TRUE(brj_scan_page_rows(pg, collect, &c, err, sizeof err));
  ASSERT_EQ_INT(buf[0], 0);
  ASSERT_EQ_INT(buf[1], 0xff);
  ASSERT_EQ_INT(buf[2], 0xe0);
  brj_scan_page_free(pg);
}

TEST(page_layout_colour_never_passes_the_jpeg_through) {
  size_t len;
  uint8_t *j = make_jpeg(64, 48, &len);
  uint8_t plain[64 * 3 * 48], placed[64 * 3 * 48];
  char err[64];
  for (int k = 0; k < 4; k++) {
    // 0: as sent; 1: cropped; 2: moved; 3: adjusted
    brj_scan_layout_t l = {.a = {0, 0, 64, 48}, .width = 64, .height = 48, .used = 64};
    uint8_t tone[256];
    for (int i = 0; i < 256; i++)
      tone[i] = (uint8_t)~i;
    if (k == 1)
      l.width = l.used = 63;
    if (k == 2)
      l.top = 1;
    brj_scan_page_t *pg = brj_scan_page_new_layout(1, BRJ_SCAN_COLOR, 300, &l,
                                                   k == 3 ? tone : NULL, false);
    ASSERT_TRUE(pg);
    ASSERT_TRUE(feed_jpeg(pg, j, len, 1000, 48));
    ASSERT_TRUE(brj_scan_page_finish(pg));
    ASSERT_EQ_INT(pg->jpeg_intact, k == 0);
    collect_t c = {k ? placed : plain, pg->row_bytes, 0, 48};
    ASSERT_TRUE(brj_scan_page_rows(pg, collect, &c, err, sizeof err));
    ASSERT_EQ_INT(c.rows, 48);
    if (k == 1)
      ASSERT_TRUE(memcmp(placed + 63 * 3, plain + 64 * 3, 63 * 3) == 0);
    if (k == 2) {
      ASSERT_TRUE(all_bytes(placed, 64 * 3, 0xff));
      ASSERT_TRUE(memcmp(placed + 64 * 3, plain, 47 * 64 * 3) == 0);
    }
    if (k == 3)
      ASSERT_EQ_INT(placed[100], 255 - plain[100]);
    brj_scan_page_free(pg);
  }
  free(j);
}

TEST(every_windows_layout_makes_a_page) {
  // A layout the page refuses would surface only after the paper has moved.
  const brj_scan_profile_t profiles[] = {BRJ_SCAN_PROFILE_WIA, BRJ_SCAN_PROFILE_TWAIN};
  const brj_scan_mode_t modes[] = {BRJ_SCAN_GRAY, BRJ_SCAN_LINEART};
  int refused = 0, made = 0;
  for (int p = 0; p < 2; p++) {
    const brj_scan_caps_t *c = brj_model_j470dw_scan(profiles[p])->scan;
    for (size_t r = 0; r < c->num_resolutions; r++)
      for (int k = 0; k < 4; k++)
        for (int w = 300; w <= 21600; w += 25) {
          int dpi = c->resolutions[r];
          bool adf = k & 1;
          brj_scan_mode_t m = modes[k / 2];
          brj_scan_area_t a = {0, 0, w, 29700};
          brj_scan_layout_t l;
          char err[128];
          if (!brj_scan_layout(c, dpi, m, &a, adf, c->win.area_width * dpi / 1000, 0, &l, err,
                               sizeof err))
            continue;
          brj_scan_page_t *pg = brj_scan_page_new_layout(1, m, dpi, &l, NULL, adf);
          if (pg)
            made++;
          else if (refused++ < 5)
            printf("  no page: profile %d, %d dpi, width %d, adf %d\n", p, dpi, w, adf);
          brj_scan_page_free(pg);
        }
  }
  ASSERT_TRUE(made > 10000);
  ASSERT_EQ_INT(refused, 0);
}

RUN_TESTS()
