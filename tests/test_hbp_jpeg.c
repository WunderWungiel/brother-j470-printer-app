// SPDX-License-Identifier: GPL-3.0-or-later
// JPEG pages (libbrj/hbp_jpeg.c). Equality with the Windows driver's own
// output is checked by tests/tools/test_windows_exact.py.
#include "hbp_jpeg.h"
#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <jpeglib.h>

typedef struct {
  uint8_t *d;
  size_t n;
} mem_t;

static bool mem_write(void *ctx, const void *buf, size_t len) {
  mem_t *m = ctx;
  m->d = realloc(m->d, m->n + len + 1);
  memcpy(m->d + m->n, buf, len);
  m->n += len;
  return true;
}

static brj_hbp_settings_t resolve(const char *media_type, bool color) {
  brj_hbp_request_t rq = {.media = "iso_a6_105x148mm", .media_type = media_type,
                          .color = color, .quality = IPP_QUALITY_NORMAL,
                          .photographic = true, .speed_transfer = true};
  brj_hbp_settings_t s;
  char err[128];
  if (!brj_hbp_resolve(brj_model_j470dw(), &rq, &s, err, sizeof err))
    abort();
  return s;
}

// Prints an A6 page whose top left quarter is blue; returns the stream.
static mem_t print(const brj_hbp_settings_t *s) {
  const unsigned w = s->src_width, h = s->src_height;
  brj_page_t *p = brj_page_new(w, h, s->src_dpi, 3);
  uint8_t *line = malloc(3 * w);
  for (unsigned y = 0; y < h; y++) {
    memset(line, 0xFF, 3 * w);
    for (unsigned x = 0; y < h / 2 && x < w / 2; x++)
      line[3 * x] = line[3 * x + 1] = 0;
    brj_page_line(p, line);
  }
  mem_t m = {0};
  size_t len = 0;
  if (!brj_hbp_jpeg_page(s, p, mem_write, &m, &len) || len != m.n)
    abort();
  free(line);
  brj_page_free(p);
  return m;
}

// Joins the data blocks after the page header. *last: size of the last one.
static mem_t payload(const mem_t *m, size_t *smallest, size_t *largest) {
  size_t at = 5;
  while (memcmp(m->d + at, "X\0\0G", 4) != 0)
    at++;
  mem_t j = {0};
  *smallest = 65536, *largest = 0;
  size_t prev = 0;
  for (at += 3; m->d[at] == 'G' && (m->d[at + 1] | m->d[at + 2]);) {
    size_t n = m->d[at + 1] | (size_t)m->d[at + 2] << 8;
    mem_write(&j, m->d + at + 4, n);
    at += 4 + n;
    if (prev && prev < *smallest)
      *smallest = prev;
    *largest = n > *largest ? n : *largest;
    prev = n;
  }
  if (memcmp(m->d + at, "G\0\0\xFF", 4) != 0 || at + 4 != m->n)
    abort();
  return j;
}

// Pixel (x, y) of the JPEG.
static void decode(const mem_t *j, unsigned x, unsigned y, unsigned size[2], uint8_t rgb[3]) {
  struct jpeg_decompress_struct c;
  struct jpeg_error_mgr e;
  c.err = jpeg_std_error(&e);
  jpeg_create_decompress(&c);
  jpeg_mem_src(&c, j->d, j->n);
  jpeg_read_header(&c, TRUE);
  jpeg_start_decompress(&c);
  size[0] = c.output_width, size[1] = c.output_height;
  uint8_t *line = malloc(3 * c.output_width);
  for (unsigned i = 0; i <= y; i++)
    jpeg_read_scanlines(&c, &line, 1);
  memcpy(rgb, line + 3 * x, 3);
  free(line);
  jpeg_destroy_decompress(&c);
}

TEST(page_header) {
  brj_hbp_settings_t s = resolve("stationery", true);
  ASSERT_TRUE(s.jpeg);
  mem_t m = print(&s);
  static const uint8_t start[] = {0x1B, 0x7C, 2, 0, 12, 'R', 3, 3, 'q', 2, 2, 'p'};
  ASSERT_TRUE(memcmp(m.d, start, sizeof start) == 0);
  ASSERT_EQ_INT(m.d[12] | m.d[13] << 8, s.src_width);
  ASSERT_EQ_INT(m.d[14] | m.d[15] << 8, s.src_height);
  free(m.d);
}

// R is that of dot pages, but for 03 06; h tells the printer how to mix the colours.
TEST(header_follows_paper_and_colours) {
  static const struct {
    const char *media, *type;
    brj_colors_t colors;
    bool fast, slow_drying;
    uint8_t R[2], h;
  } cases[] = {
      {"iso_a6_105x148mm", "stationery", BRJ_COLORS_AUTO, false, false, {3, 3}, 2},
      {"iso_a6_105x148mm", "stationery", BRJ_COLORS_NATURAL, false, false, {3, 3}, 0},
      {"iso_a6_105x148mm", "stationery", BRJ_COLORS_NONE, false, false, {3, 3}, 4},
      {"iso_a6_105x148mm", "stationery", BRJ_COLORS_AUTO, false, true, {3, 3}, 3},
      {"iso_a6_105x148mm", "stationery-inkjet", BRJ_COLORS_AUTO, false, false, {3, 4}, 0},
      {"iso_a6_105x148mm", "stationery-inkjet", BRJ_COLORS_VIVID, false, false, {3, 4}, 2},
      {"iso_a6_105x148mm", "photographic-glossy", BRJ_COLORS_NONE, false, false, {3, 4}, 4},
      {"iso_a6_105x148mm", "photographic-glossy", BRJ_COLORS_AUTO, true, false, {3, 4}, 0},
      {"na_index-4x6_4x6in", "photographic-glossy", BRJ_COLORS_AUTO, true, false, {2, 3}, 0},
      {"na_index-4x6_4x6in", "photographic-glossy", BRJ_COLORS_AUTO, false, false, {3, 4}, 0},
  };
  for (size_t i = 0; i < sizeof cases / sizeof *cases; i++) {
    brj_hbp_request_t rq = {.media = cases[i].media, .media_type = cases[i].type,
                            .color = true, .color_mode = cases[i].colors,
                            .quality = cases[i].fast ? IPP_QUALITY_DRAFT : IPP_QUALITY_NORMAL,
                            .photographic = !cases[i].fast,
                            .slow_drying = cases[i].slow_drying, .speed_transfer = true};
    brj_hbp_settings_t s;
    char err[128];
    ASSERT_TRUE(brj_hbp_resolve(brj_model_j470dw(), &rq, &s, err, sizeof err));
    ASSERT_TRUE(s.jpeg);
    mem_t m = print(&s);
    ASSERT_EQ_INT(m.d[6], cases[i].R[0]);
    ASSERT_EQ_INT(m.d[7], cases[i].R[1]);
    size_t at = 16;
    while (memcmp(m.d + at, "y\0Y\0\0X", 6) != 0)
      at++;
    ASSERT_EQ_INT(m.d[at - 2], 'h');
    ASSERT_EQ_INT(m.d[at - 1], cases[i].h);
    free(m.d);
  }
}

// Mixed from all four inks on paper that dries slowly, but still not colour.
TEST(plain_greyscale_is_never_jpeg) {
  brj_hbp_request_t rq = {.media = "iso_a6_105x148mm", .media_type = "stationery",
                          .quality = IPP_QUALITY_NORMAL, .photographic = true,
                          .slow_drying = true, .speed_transfer = true};
  brj_hbp_settings_t s;
  char err[128];
  ASSERT_TRUE(brj_hbp_resolve(brj_model_j470dw(), &rq, &s, err, sizeof err));
  ASSERT_TRUE(!s.jpeg);
}

TEST(page_is_a_jpeg_in_blocks) {
  brj_hbp_settings_t s = resolve("photographic-glossy", true);
  ASSERT_TRUE(s.jpeg);
  mem_t m = print(&s);
  size_t smallest, largest;
  mem_t j = payload(&m, &smallest, &largest);
  // Blocks go out once fewer than 256 of 1024 bytes are free.
  ASSERT_TRUE(smallest > 768 && largest <= 1024);
  unsigned size[2];
  uint8_t rgb[3];
  decode(&j, 100, 100, size, rgb);
  ASSERT_EQ_INT(size[0], s.src_width);
  ASSERT_EQ_INT(size[1], s.src_height);
  ASSERT_TRUE(rgb[0] < 4 && rgb[1] < 4 && rgb[2] > 250);
  decode(&j, size[0] - 1, 100, size, rgb);
  ASSERT_TRUE(rgb[0] > 250 && rgb[1] > 250 && rgb[2] > 250);
  free(j.d);
  free(m.d);
}

TEST(greyscale_has_no_colour) {
  brj_hbp_settings_t s = resolve("photographic-glossy", false);
  ASSERT_TRUE(s.jpeg);
  mem_t m = print(&s);
  size_t a, b;
  mem_t j = payload(&m, &a, &b);
  unsigned size[2];
  uint8_t rgb[3];
  decode(&j, 100, 100, size, rgb);
  ASSERT_EQ_INT(rgb[0], 29); // the luminance of blue
  ASSERT_EQ_INT(rgb[1], 29);
  ASSERT_EQ_INT(rgb[2], 29);
  free(j.d);
  free(m.d);
}

RUN_TESTS()
