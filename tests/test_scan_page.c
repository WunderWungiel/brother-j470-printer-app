// Page assembly and decoding: PackBits, RLENGTH rows, JPEG pages (scan.md §4).
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <jpeglib.h>

#include "brj.h"
#include "test.h"

// --- helpers ---

// A deterministic gradient JPEG, quality 95, 4:2:0 (libjpeg's default for RGB).
static uint8_t *make_jpeg(unsigned w, unsigned h, size_t *len) {
  struct jpeg_compress_struct ci;
  struct jpeg_error_mgr jerr;
  ci.err = jpeg_std_error(&jerr);
  jpeg_create_compress(&ci);
  unsigned char *out = NULL;
  unsigned long outlen = 0;
  jpeg_mem_dest(&ci, &out, &outlen);
  ci.image_width = w;
  ci.image_height = h;
  ci.input_components = 3;
  ci.in_color_space = JCS_RGB;
  jpeg_set_defaults(&ci);
  jpeg_set_quality(&ci, 95, TRUE);
  jpeg_start_compress(&ci, TRUE);
  uint8_t *row = malloc(3 * w);
  while (ci.next_scanline < h) {
    unsigned y = ci.next_scanline;
    for (unsigned x = 0; x < w; x++) {
      row[3 * x] = (uint8_t)(x * 255 / (w - 1));
      row[3 * x + 1] = (uint8_t)(y * 255 / (h - 1));
      row[3 * x + 2] = (uint8_t)((x + y) * 2);
    }
    JSAMPROW rp = row;
    jpeg_write_scanlines(&ci, &rp, 1);
  }
  jpeg_finish_compress(&ci);
  jpeg_destroy_compress(&ci);
  free(row);
  *len = outlen;
  return out;
}

// Feed buf to pg as 0x64 chunks of at most `slice` bytes; the last carries
// final_rows, the others a smaller count.
static bool feed_jpeg(brj_scan_page_t *pg, const uint8_t *buf, size_t len, size_t slice,
                      unsigned final_rows) {
  for (size_t off = 0; off < len; off += slice) {
    size_t n = len - off < slice ? len - off : slice;
    bool last = off + n == len;
    brj_scan_chunk_t c = {.kind = BRJ_CHUNK_JPEG, .id = 0x64, .page = pg->number,
                          .rows_done = last ? final_rows : 0, .payload = buf + off, .len = n};
    if (!brj_scan_page_add(pg, &c))
      return false;
  }
  return true;
}

static bool add_row(brj_scan_page_t *pg, bool packed, const uint8_t *p, size_t n) {
  brj_scan_chunk_t c = {.kind = packed ? BRJ_CHUNK_ROW : BRJ_CHUNK_RAW_ROW,
                        .id = packed ? 0x42 : 0x40, .page = pg->number,
                        .payload = p, .len = n};
  return brj_scan_page_add(pg, &c);
}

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
  brj_scan_page_finish(pg);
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
  brj_scan_page_finish(pg);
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
  brj_scan_page_finish(pg);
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
  brj_scan_page_finish(pg);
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
  brj_scan_page_finish(pg);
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
  brj_scan_page_finish(pg);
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
  brj_scan_page_finish(pg);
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
  brj_scan_page_finish(pg);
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
  brj_scan_page_finish(pg);
  uint8_t *buf = malloc(64 * 3 * 48);
  collect_t c = {buf, 64 * 3, 0, 48};
  char err[128] = "";
  ASSERT_TRUE(!brj_scan_page_rows(pg, collect, &c, err, sizeof err));
  ASSERT_TRUE(err[0] != '\0');
  free(buf);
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
  brj_scan_page_finish(pg);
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

RUN_TESTS()
