// SPDX-License-Identifier: GPL-3.0-or-later
// Page writers: PNM, PNG, JPEG, and the atomic .part rename.
#define _XOPEN_SOURCE 700
#include <ftw.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <png.h>

#include "brj.h"
#include "scan_util.h"
#include "test.h"

static char tmpdir[256];

static const char *tmp_path(const char *name) {
  static char p[512];
  if (!tmpdir[0]) {
    const char *t = getenv("TMPDIR");
    snprintf(tmpdir, sizeof tmpdir, "%s/brj-scan-out-XXXXXX", t && *t ? t : "/tmp");
    if (!mkdtemp(tmpdir))
      abort();
  }
  snprintf(p, sizeof p, "%s/%s", tmpdir, name);
  return p;
}

static int rm_one(const char *p, const struct stat *st, int flag, struct FTW *ftw) {
  (void)st;
  (void)flag;
  (void)ftw;
  return remove(p);
}

__attribute__((destructor)) static void rm_tmpdir(void) {
  if (tmpdir[0])
    nftw(tmpdir, rm_one, 8, FTW_DEPTH | FTW_PHYS);
}

static bool exists(const char *p) {
  struct stat st;
  return stat(p, &st) == 0;
}

static bool part_exists(const char *path) {
  char p[600];
  snprintf(p, sizeof p, "%s.part", path);
  return exists(p);
}

static uint8_t *slurp(const char *p, size_t *len) {
  FILE *f = fopen(p, "rb");
  if (!f)
    return NULL;
  fseek(f, 0, SEEK_END);
  long n = ftell(f);
  fseek(f, 0, SEEK_SET);
  uint8_t *b = malloc((size_t)n + 1);
  *len = fread(b, 1, (size_t)n, f);
  fclose(f);
  return b;
}

static void finish_ok(brj_scan_page_t *pg) {
  if (!brj_scan_page_finish(pg)) {
    fprintf(stderr, "a valid test page was rejected\n");
    abort();
  }
}

static brj_scan_page_t *grey_page(void) {
  brj_scan_px_area_t a = {0, 0, 16, 4};
  brj_scan_page_t *pg = brj_scan_page_new(1, BRJ_SCAN_GRAY, 300, &a, false);
  uint8_t row[16];
  for (int y = 0; y < 4; y++) {
    for (int x = 0; x < 16; x++)
      row[x] = (uint8_t)(y * 16 + x);
    add_row(pg, false, row, sizeof row);
  }
  finish_ok(pg);
  return pg;
}

static brj_scan_page_t *lineart_page(void) {
  brj_scan_px_area_t a = {0, 0, 10, 3};
  brj_scan_page_t *pg = brj_scan_page_new(1, BRJ_SCAN_LINEART, 300, &a, false);
  static const uint8_t rows[3][2] = {{0x80, 0x00}, {0xff, 0xc0}, {0x55, 0x40}};
  for (int y = 0; y < 3; y++)
    add_row(pg, false, rows[y], 2);
  finish_ok(pg);
  return pg;
}

static brj_scan_page_t *jpeg_page(unsigned final_rows, uint8_t **jpeg, size_t *len) {
  *jpeg = make_jpeg(64, 48, len);
  brj_scan_px_area_t a = {0, 0, 64, 48};
  brj_scan_page_t *pg = brj_scan_page_new(1, BRJ_SCAN_COLOR, 300, &a, false);
  feed_jpeg(pg, *jpeg, *len, 500, final_rows);
  finish_ok(pg);
  return pg;
}

TEST(out_format_from_path) {
  brj_out_format_t f;
  ASSERT_TRUE(brj_out_format_from_path("a/b.PNG", &f) && f == BRJ_OUT_PNG);
  ASSERT_TRUE(brj_out_format_from_path("x.jpeg", &f) && f == BRJ_OUT_JPEG);
  ASSERT_TRUE(brj_out_format_from_path("x.Jpg", &f) && f == BRJ_OUT_JPEG);
  ASSERT_TRUE(brj_out_format_from_path("x.pbm", &f) && f == BRJ_OUT_PNM);
  ASSERT_TRUE(brj_out_format_from_path("x.ppm", &f) && f == BRJ_OUT_PNM);
  ASSERT_TRUE(!brj_out_format_from_path("x.tiff", &f));
  ASSERT_TRUE(!brj_out_format_from_path("png", &f));
  ASSERT_TRUE(!brj_out_format_from_path("dir.png/x", &f));
}

TEST(out_pnm_grey) {
  brj_scan_page_t *pg = grey_page();
  const char *p = tmp_path("g.pgm");
  char err[256] = "";
  ASSERT_TRUE(brj_scan_page_write(pg, BRJ_OUT_PNM, p, err, sizeof err));
  ASSERT_TRUE(!part_exists(p));
  size_t n;
  uint8_t *b = slurp(p, &n);
  static const char hdr[] = "P5\n16 4\n255\n";
  ASSERT_EQ_INT(n, strlen(hdr) + 64);
  ASSERT_TRUE(memcmp(b, hdr, strlen(hdr)) == 0);
  for (int i = 0; i < 64; i++)
    ASSERT_EQ_INT(b[strlen(hdr) + (size_t)i], i);
  free(b);
  brj_scan_page_free(pg);
}

TEST(out_pnm_lineart) {
  brj_scan_page_t *pg = lineart_page();
  const char *p = tmp_path("l.pbm");
  char err[256] = "";
  ASSERT_TRUE(brj_scan_page_write(pg, BRJ_OUT_PNM, p, err, sizeof err));
  size_t n;
  uint8_t *b = slurp(p, &n);
  static const uint8_t want[] = "P4\n10 3\n\x80\x00\xff\xc0\x55\x40";
  ASSERT_EQ_INT(n, sizeof want - 1);
  ASSERT_TRUE(memcmp(b, want, n) == 0);
  free(b);
  brj_scan_page_free(pg);
}

TEST(out_pnm_colour) {
  uint8_t *j;
  size_t len;
  brj_scan_page_t *pg = jpeg_page(48, &j, &len);
  const char *p = tmp_path("c.ppm");
  char err[256] = "";
  ASSERT_TRUE(brj_scan_page_write(pg, BRJ_OUT_PNM, p, err, sizeof err));
  size_t n;
  uint8_t *b = slurp(p, &n);
  static const char hdr[] = "P6\n64 48\n255\n";
  ASSERT_EQ_INT(n, strlen(hdr) + 64 * 48 * 3);
  ASSERT_TRUE(memcmp(b, hdr, strlen(hdr)) == 0);
  free(b);
  free(j);
  brj_scan_page_free(pg);
}

// Reads a PNG: rows into a fresh buffer, plus its header facts.
typedef struct {
  png_uint_32 w, h, ppm_x, ppm_y;
  int depth, ctype, unit;
  uint8_t *rows;
  size_t rowbytes;
} png_read_t;

static bool read_png(const char *path, png_read_t *r) {
  FILE *f = fopen(path, "rb");
  if (!f)
    return false;
  png_structp ps = png_create_read_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
  png_infop pi = png_create_info_struct(ps);
  if (setjmp(png_jmpbuf(ps))) {
    png_destroy_read_struct(&ps, &pi, NULL);
    fclose(f);
    return false;
  }
  png_init_io(ps, f);
  png_read_info(ps, pi);
  r->w = png_get_image_width(ps, pi);
  r->h = png_get_image_height(ps, pi);
  r->depth = png_get_bit_depth(ps, pi);
  r->ctype = png_get_color_type(ps, pi);
  png_get_pHYs(ps, pi, &r->ppm_x, &r->ppm_y, &r->unit);
  r->rowbytes = png_get_rowbytes(ps, pi);
  r->rows = malloc(r->rowbytes * r->h);
  for (png_uint_32 y = 0; y < r->h; y++)
    png_read_row(ps, r->rows + y * r->rowbytes, NULL);
  png_read_end(ps, NULL);
  png_destroy_read_struct(&ps, &pi, NULL);
  fclose(f);
  return true;
}

TEST(out_png_lineart_inverted) {
  brj_scan_page_t *pg = lineart_page();
  const char *p = tmp_path("l.png");
  char err[256] = "";
  ASSERT_TRUE(brj_scan_page_write(pg, BRJ_OUT_PNG, p, err, sizeof err));
  png_read_t r = {0};
  ASSERT_TRUE(read_png(p, &r));
  ASSERT_EQ_INT(r.w, 10);
  ASSERT_EQ_INT(r.h, 3);
  ASSERT_EQ_INT(r.depth, 1);
  ASSERT_EQ_INT(r.ctype, PNG_COLOR_TYPE_GRAY);
  ASSERT_EQ_INT(r.rows[0], 0x7f);
  ASSERT_EQ_INT(r.rows[1] & 0xc0, 0xc0);
  ASSERT_EQ_INT(r.rows[2], 0x00); // row 1: ff c0
  ASSERT_EQ_INT(r.rows[3] & 0xc0, 0x00);
  ASSERT_EQ_INT(r.unit, PNG_RESOLUTION_METER);
  ASSERT_EQ_INT(r.ppm_x, 11811);
  ASSERT_EQ_INT(r.ppm_y, 11811);
  free(r.rows);
  brj_scan_page_free(pg);
}

TEST(out_png_grey) {
  brj_scan_page_t *pg = grey_page();
  const char *p = tmp_path("g.png");
  char err[256] = "";
  ASSERT_TRUE(brj_scan_page_write(pg, BRJ_OUT_PNG, p, err, sizeof err));
  png_read_t r = {0};
  ASSERT_TRUE(read_png(p, &r));
  ASSERT_EQ_INT(r.w, 16);
  ASSERT_EQ_INT(r.h, 4);
  ASSERT_EQ_INT(r.depth, 8);
  ASSERT_EQ_INT(r.ctype, PNG_COLOR_TYPE_GRAY);
  for (int i = 0; i < 64; i++)
    ASSERT_EQ_INT(r.rows[i], i);
  free(r.rows);
  brj_scan_page_free(pg);
}

TEST(out_png_colour) {
  uint8_t *j;
  size_t len;
  brj_scan_page_t *pg = jpeg_page(48, &j, &len);
  const char *p = tmp_path("c.png");
  char err[256] = "";
  ASSERT_TRUE(brj_scan_page_write(pg, BRJ_OUT_PNG, p, err, sizeof err));
  png_read_t r = {0};
  ASSERT_TRUE(read_png(p, &r));
  ASSERT_EQ_INT(r.w, 64);
  ASSERT_EQ_INT(r.h, 48);
  ASSERT_EQ_INT(r.depth, 8);
  ASSERT_EQ_INT(r.ctype, PNG_COLOR_TYPE_RGB);
  free(r.rows);
  free(j);
  brj_scan_page_free(pg);
}

TEST(out_jpeg_intact_passthrough) {
  uint8_t *j;
  size_t len;
  brj_scan_page_t *pg = jpeg_page(48, &j, &len);
  ASSERT_TRUE(pg->jpeg_intact);
  const char *p = tmp_path("c.jpg");
  char err[256] = "";
  ASSERT_TRUE(brj_scan_page_write(pg, BRJ_OUT_JPEG, p, err, sizeof err));
  size_t n;
  uint8_t *b = slurp(p, &n);
  ASSERT_EQ_INT(n, pg->jpeg_len);
  ASSERT_TRUE(memcmp(b, pg->jpeg, n) == 0);
  free(b);
  free(j);
  brj_scan_page_free(pg);
}

// Decodes a JPEG file: dims, components, density, and the rows.
typedef struct {
  unsigned w, h, comps, xd, yd, unit;
  uint8_t *rows;
} jpeg_read_t;

static bool read_jpeg(const char *path, jpeg_read_t *r) {
  size_t n;
  uint8_t *b = slurp(path, &n);
  if (!b)
    return false;
  struct jpeg_decompress_struct di;
  struct jpeg_error_mgr jerr;
  di.err = jpeg_std_error(&jerr);
  jpeg_create_decompress(&di);
  jpeg_mem_src(&di, b, n);
  jpeg_read_header(&di, TRUE);
  jpeg_start_decompress(&di);
  r->w = di.output_width;
  r->h = di.output_height;
  r->comps = (unsigned)di.output_components;
  r->xd = di.X_density;
  r->yd = di.Y_density;
  r->unit = di.density_unit;
  r->rows = malloc((size_t)r->w * r->comps * r->h);
  while (di.output_scanline < di.output_height) {
    JSAMPROW rp = r->rows + (size_t)di.output_scanline * r->w * r->comps;
    jpeg_read_scanlines(&di, &rp, 1);
  }
  jpeg_finish_decompress(&di);
  jpeg_destroy_decompress(&di);
  free(b);
  return true;
}

TEST(out_jpeg_reencoded_when_short) {
  uint8_t *j;
  size_t len;
  brj_scan_page_t *pg = jpeg_page(40, &j, &len);
  ASSERT_TRUE(!pg->jpeg_intact);
  const char *p = tmp_path("s.jpg");
  char err[256] = "";
  ASSERT_TRUE(brj_scan_page_write(pg, BRJ_OUT_JPEG, p, err, sizeof err));
  jpeg_read_t r = {0};
  ASSERT_TRUE(read_jpeg(p, &r));
  ASSERT_EQ_INT(r.w, 64);
  ASSERT_EQ_INT(r.h, 48);
  ASSERT_EQ_INT(r.comps, 3);
  ASSERT_EQ_INT(r.unit, 1);
  ASSERT_EQ_INT(r.xd, 300);
  ASSERT_EQ_INT(r.yd, 300);
  // The white band's mean: rows 40-47 share a 4:2:0 MCU band with the
  // gradient above, so the row next to it rings a little (~247) after the
  // lossy re-encode; the band as a whole is white.
  unsigned long sum = 0;
  for (unsigned i = 40 * 64 * 3; i < 48 * 64 * 3; i++)
    sum += r.rows[i];
  ASSERT_TRUE(sum / (8 * 64 * 3) >= 250);
  free(r.rows);
  free(j);
  brj_scan_page_free(pg);
}

TEST(out_jpeg_grey) {
  brj_scan_page_t *pg = grey_page();
  const char *p = tmp_path("g.jpg");
  char err[256] = "";
  ASSERT_TRUE(brj_scan_page_write(pg, BRJ_OUT_JPEG, p, err, sizeof err));
  jpeg_read_t r = {0};
  ASSERT_TRUE(read_jpeg(p, &r));
  ASSERT_EQ_INT(r.w, 16);
  ASSERT_EQ_INT(r.h, 4);
  ASSERT_EQ_INT(r.comps, 1);
  ASSERT_EQ_INT(r.xd, 300);
  free(r.rows);
  brj_scan_page_free(pg);
}

TEST(out_jpeg_lineart_rejected) {
  brj_scan_page_t *pg = lineart_page();
  const char *p = tmp_path("l.jpg");
  char err[256] = "";
  ASSERT_TRUE(!brj_scan_page_write(pg, BRJ_OUT_JPEG, p, err, sizeof err));
  ASSERT_TRUE(strstr(err, "line-art") != NULL);
  ASSERT_TRUE(!exists(p));
  ASSERT_TRUE(!part_exists(p));
  brj_scan_page_free(pg);
}

TEST(out_failure_leaves_nothing) {
  brj_scan_page_t *pg = grey_page();
  const char *p = tmp_path("no-such-dir/g.png");
  char err[256] = "";
  ASSERT_TRUE(!brj_scan_page_write(pg, BRJ_OUT_PNG, p, err, sizeof err));
  ASSERT_TRUE(err[0] != '\0');
  ASSERT_TRUE(!exists(p));
  ASSERT_TRUE(!part_exists(p));
  brj_scan_page_free(pg);
}

TEST(out_decode_error_leaves_nothing) {
  // A corrupt colour page fails while rows are written: no file, no .part.
  uint8_t *j;
  size_t len;
  j = make_jpeg(64, 48, &len);
  memset(j + 150, 0, 251);
  brj_scan_px_area_t a = {0, 0, 64, 48};
  brj_scan_page_t *pg = brj_scan_page_new(1, BRJ_SCAN_COLOR, 300, &a, false);
  feed_jpeg(pg, j, len, 500, 40);
  ASSERT_TRUE(!brj_scan_page_finish(pg));
  for (int f = BRJ_OUT_PNM; f <= BRJ_OUT_JPEG; f++) {
    const char *p = tmp_path("bad.out");
    char err[256] = "";
    ASSERT_TRUE(!brj_scan_page_write(pg, (brj_out_format_t)f, p, err, sizeof err));
    ASSERT_TRUE(err[0] != '\0');
    ASSERT_TRUE(!exists(p));
    ASSERT_TRUE(!part_exists(p));
  }
  free(j);
  brj_scan_page_free(pg);
}

TEST(out_overwrites_existing) {
  const char *p = tmp_path("again.pgm");
  FILE *f = fopen(p, "w");
  fputs("old", f);
  fclose(f);
  brj_scan_page_t *pg = grey_page();
  char err[256] = "";
  ASSERT_TRUE(brj_scan_page_write(pg, BRJ_OUT_PNM, p, err, sizeof err));
  size_t n;
  uint8_t *b = slurp(p, &n);
  ASSERT_TRUE(n > 3 && b[0] == 'P');
  free(b);
  brj_scan_page_free(pg);
}

RUN_TESTS()
