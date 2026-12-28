// SPDX-License-Identifier: GPL-3.0-or-later
// JPEG pages, byte for byte as Brother's Windows driver encodes them: every
// second pixel for the colours, not their mean; its own integer DCT; and
// quantisation that truncates. Tests: tests/test_hbp_jpeg.c and
// tests/tools/test_windows_exact.py.
#include "hbp_jpeg.h"

#include "filters.h"

#include <stdlib.h>
#include <string.h>

// The driver sends its buffer once fewer than SPARE bytes are free.
enum { BUFFER = 1024, SPARE = 256 };

typedef struct {
  uint16_t code;
  uint8_t bits;
} huff_t;

typedef struct {
  brj_write_fn fn;
  void *ctx;
  size_t len;
  bool ok;
  uint8_t block[4 + BUFFER]; // G, length, 0, data
  unsigned used;
  uint8_t byte; // being filled, from the top
  int free_bits;
  uint8_t quant[2][64]; // zigzag order
  huff_t dc[2][12], ac[2][256];
} jpeg_t;

static const uint8_t zigzag[64] = { // place in the row-by-row block
     0,  1,  8, 16,  9,  2,  3, 10, 17, 24, 32, 25, 18, 11,  4,  5,
    12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13,  6,  7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
    58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};

// The example tables of the JPEG standard (T.81 annex K), quantisation at
// quality 75 in zigzag order.
static const uint8_t quant[2][64] = {
    { 8,  6,  6,  7,  6,  5,  8,  7,  7,  7,  9,  9,  8, 10, 12, 20,
     13, 12, 11, 11, 12, 25, 18, 19, 15, 20, 29, 26, 31, 30, 29, 26,
     28, 28, 32, 36, 46, 39, 32, 34, 44, 35, 28, 28, 40, 55, 41, 44,
     48, 49, 52, 52, 52, 31, 39, 57, 61, 56, 50, 60, 46, 51, 52, 50},
    { 9,  9,  9, 12, 11, 12, 24, 13, 13, 24, 50, 33, 28, 33, 50, 50,
     50, 50, 50, 50, 50, 50, 50, 50, 50, 50, 50, 50, 50, 50, 50, 50,
     50, 50, 50, 50, 50, 50, 50, 50, 50, 50, 50, 50, 50, 50, 50, 50,
     50, 50, 50, 50, 50, 50, 50, 50, 50, 50, 50, 50, 50, 50, 50, 50}};

// Per table: class and number, how many codes of each length, the values.
static const uint8_t dc_tables[2][1 + 16 + 12] = {
    {0x00, 0, 1, 5, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0,
     0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11},
    {0x01, 0, 3, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0,
     0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11}};
static const uint8_t ac_tables[2][1 + 16 + 162] = {
    {0x10, 0, 2, 1, 3, 3, 2, 4, 3, 5, 5, 4, 4, 0, 0, 1, 0x7D,
     0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21, 0x31, 0x41, 0x06, 0x13, 0x51, 0x61,
     0x07, 0x22, 0x71, 0x14, 0x32, 0x81, 0x91, 0xA1, 0x08, 0x23, 0x42, 0xB1, 0xC1, 0x15, 0x52,
     0xD1, 0xF0, 0x24, 0x33, 0x62, 0x72, 0x82, 0x09, 0x0A, 0x16, 0x17, 0x18, 0x19, 0x1A, 0x25,
     0x26, 0x27, 0x28, 0x29, 0x2A, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3A, 0x43, 0x44, 0x45,
     0x46, 0x47, 0x48, 0x49, 0x4A, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5A, 0x63, 0x64,
     0x65, 0x66, 0x67, 0x68, 0x69, 0x6A, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7A, 0x83,
     0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8A, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99,
     0x9A, 0xA2, 0xA3, 0xA4, 0xA5, 0xA6, 0xA7, 0xA8, 0xA9, 0xAA, 0xB2, 0xB3, 0xB4, 0xB5, 0xB6,
     0xB7, 0xB8, 0xB9, 0xBA, 0xC2, 0xC3, 0xC4, 0xC5, 0xC6, 0xC7, 0xC8, 0xC9, 0xCA, 0xD2, 0xD3,
     0xD4, 0xD5, 0xD6, 0xD7, 0xD8, 0xD9, 0xDA, 0xE1, 0xE2, 0xE3, 0xE4, 0xE5, 0xE6, 0xE7, 0xE8,
     0xE9, 0xEA, 0xF1, 0xF2, 0xF3, 0xF4, 0xF5, 0xF6, 0xF7, 0xF8, 0xF9, 0xFA},
    {0x11, 0, 2, 1, 2, 4, 4, 3, 4, 7, 5, 4, 4, 0, 1, 2, 0x77,
     0x00, 0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31, 0x06, 0x12, 0x41, 0x51, 0x07, 0x61,
     0x71, 0x13, 0x22, 0x32, 0x81, 0x08, 0x14, 0x42, 0x91, 0xA1, 0xB1, 0xC1, 0x09, 0x23, 0x33,
     0x52, 0xF0, 0x15, 0x62, 0x72, 0xD1, 0x0A, 0x16, 0x24, 0x34, 0xE1, 0x25, 0xF1, 0x17, 0x18,
     0x19, 0x1A, 0x26, 0x27, 0x28, 0x29, 0x2A, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3A, 0x43, 0x44,
     0x45, 0x46, 0x47, 0x48, 0x49, 0x4A, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5A, 0x63,
     0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6A, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7A,
     0x82, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8A, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97,
     0x98, 0x99, 0x9A, 0xA2, 0xA3, 0xA4, 0xA5, 0xA6, 0xA7, 0xA8, 0xA9, 0xAA, 0xB2, 0xB3, 0xB4,
     0xB5, 0xB6, 0xB7, 0xB8, 0xB9, 0xBA, 0xC2, 0xC3, 0xC4, 0xC5, 0xC6, 0xC7, 0xC8, 0xC9, 0xCA,
     0xD2, 0xD3, 0xD4, 0xD5, 0xD6, 0xD7, 0xD8, 0xD9, 0xDA, 0xE2, 0xE3, 0xE4, 0xE5, 0xE6, 0xE7,
     0xE8, 0xE9, 0xEA, 0xF2, 0xF3, 0xF4, 0xF5, 0xF6, 0xF7, 0xF8, 0xF9, 0xFA}};

static void out(jpeg_t *j, const void *buf, size_t len) {
  j->ok = j->ok && j->fn(j->ctx, buf, len);
  j->len += len;
}

static void send_block(jpeg_t *j) {
  j->block[0] = 'G';
  j->block[1] = (uint8_t)j->used;
  j->block[2] = (uint8_t)(j->used >> 8);
  j->block[3] = 0;
  if (j->used)
    out(j, j->block, 4 + j->used);
  j->used = 0;
}

static void add(jpeg_t *j, const void *bytes, unsigned n) {
  memcpy(j->block + 4 + j->used, bytes, n);
  j->used += n;
}

static void put_bits(jpeg_t *j, unsigned value, int bits) {
  while (bits) {
    int n = bits < j->free_bits ? bits : j->free_bits;
    bits -= n;
    j->free_bits -= n;
    j->byte |= (uint8_t)((value >> bits & ((1u << n) - 1)) << j->free_bits);
    if (!j->free_bits) {
      add(j, &j->byte, 1);
      if (j->byte == 0xFF)
        add(j, &(uint8_t){0}, 1);
      j->byte = 0;
      j->free_bits = 8;
    }
  }
}

static void make_codes(const uint8_t *table, huff_t *codes) {
  const uint8_t *count = table + 1, *value = table + 17;
  uint16_t code = 0;
  for (uint8_t bits = 1; bits <= 16; bits++, code = (uint16_t)(code << 1))
    for (int i = 0; i < count[bits - 1]; i++)
      codes[*value++] = (huff_t){code++, bits};
}

static void file_header(jpeg_t *j, unsigned width, unsigned height) {
  static const uint8_t start[] = {
      0xFF, 0xD8, 0xFF, 0xE0, 0, 16, 'J', 'F', 'I', 'F', 0, 1, 0,
      1, 600 >> 8, 600 & 0xFF, 600 >> 8, 600 & 0xFF, 0, 0,
      0xFF, 0xFE, 0, 33};
  static const char comment[] = "Compressed by Brother Ind.,Ltd.";
  add(j, start, sizeof start);
  add(j, comment, sizeof comment - 1);
  add(j, (uint8_t[]){0xFF, 0xDB, 0, 132, 0}, 5);
  add(j, quant[0], 64);
  add(j, (uint8_t[]){1}, 1);
  add(j, quant[1], 64);
  add(j, (uint8_t[]){0xFF, 0xDD, 0, 4, 0, 0}, 6);
  add(j, (uint8_t[]){0xFF, 0xC0, 0, 17, 8, (uint8_t)(height >> 8), (uint8_t)height,
                     (uint8_t)(width >> 8), (uint8_t)width, 3,
                     1, 0x21, 0, 2, 0x11, 1, 3, 0x11, 1}, 19);
  add(j, (uint8_t[]){0xFF, 0xC4, 418 >> 8, 418 & 0xFF}, 4);
  for (int t = 0; t < 2; t++) {
    add(j, dc_tables[t], sizeof dc_tables[t]);
    add(j, ac_tables[t], sizeof ac_tables[t]);
    make_codes(dc_tables[t], j->dc[t]);
    make_codes(ac_tables[t], j->ac[t]);
  }
  add(j, (uint8_t[]){0xFF, 0xDA, 0, 12, 3, 1, 0, 2, 0x11, 3, 0x11, 0, 63, 0}, 14);
}

// v[0 .. 63] in rows; the result is transposed by each of the two passes.
static void dct(int v[64]) {
  int t[64], *in = v, *o = t;
  for (int pass = 0; pass < 2; pass++, in = t, o = v)
    for (int i = 0; i < 8; i++) {
      const int *s = in + 8 * i;
      int *d = o + i;
      int a0 = s[0] + s[7], a1 = s[1] + s[6], a2 = s[2] + s[5], a3 = s[3] + s[4];
      int b0 = s[0] - s[7], b1 = s[1] - s[6], b2 = s[2] - s[5], b3 = s[3] - s[4];
      d[0] = ((a1 + a2 + a0 + a3) * 0xB505 + 0x8000) >> 16;
      d[32] = ((a0 + a3 - a1 - a2) * 0xB505 + 0x8000) >> 16;
      a0 -= a3;
      a1 -= a2;
      d[16] = (a0 * 0xEC83 + a1 * 0x61F8 + 0x8000) >> 16;
      d[48] = (a0 * 0x61F8 - a1 * 0xEC83 + 0x8000) >> 16;
      int c = ((b1 + b2) * 0xB505 + 0x8000) >> 16;
      int e = ((b1 - b2) * 0xB505 + 0x8000) >> 16;
      int p = b0 + c, q = b0 - c, r = b3 + e, u = b3 - e;
      d[8] = (r * 0x31F1 + p * 0xFB15 + 0x8000) >> 16;
      d[56] = (p * 0x31F1 - r * 0xFB15 + 0x8000) >> 16;
      d[40] = (u * 0xD4DB + q * 0x8E3A + 0x8000) >> 16;
      d[24] = (q * 0xD4DB - u * 0x8E3A + 0x8000) >> 16;
    }
}

static void put_value(jpeg_t *j, const huff_t *codes, int run, int v) {
  int bits = 0;
  for (int m = abs(v); m; m >>= 1)
    bits++;
  const huff_t *h = &codes[run << 4 | bits];
  put_bits(j, h->code, h->bits);
  put_bits(j, (unsigned)(v < 0 ? v - 1 : v) & ((1u << bits) - 1), bits);
}

// One block of 8 x 8 samples, less 128. table: 0 brightness, 1 colour.
static void put_block(jpeg_t *j, int v[64], int table, int *last_dc) {
  if (BUFFER - j->used < SPARE)
    send_block(j);
  dct(v);
  int z[64], last = 0;
  for (int i = 0; i < 64; i++) {
    z[i] = (v[zigzag[i]] >> 2) / quant[table][i];
    if (z[i])
      last = i;
  }
  put_value(j, j->dc[table], 0, z[0] - *last_dc);
  *last_dc = z[0];
  int run = 0;
  for (int i = 1; i <= last; i++) {
    if (!z[i]) {
      if (++run == 16) {
        put_bits(j, j->ac[table][0xF0].code, j->ac[table][0xF0].bits);
        run = 0;
      }
      continue;
    }
    put_value(j, j->ac[table], run, z[i]);
    run = 0;
  }
  if (last < 63)
    put_bits(j, j->ac[table][0].code, j->ac[table][0].bits);
}

static int byte_range(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }

static void to_ycc(uint8_t *px, unsigned n, bool grey) {
  for (; n--; px += 3) {
    const int r = px[0], g = px[1], b = px[2];
    px[0] = (uint8_t)byte_range((r * 0x4C8B + g * 0x9646 + b * 0x1D2F + 0x8000) >> 16);
    px[1] = px[2] = 128;
    if (grey)
      continue;
    px[1] = (uint8_t)byte_range((((b + 1) * 0x8000 - g * 0x54CE - r * 0x2B32) >> 16) + 128);
    px[2] = (uint8_t)byte_range((((r + 1) * 0x8000 - g * 0x6B2F - b * 0x14D1) >> 16) + 128);
  }
}

// The scan. Past the right edge a line's last sample repeats, past the bottom
// the block's last one of all; a whole block outside is middle grey.
static bool scan(jpeg_t *j, const brj_page_t *page, unsigned width, unsigned height,
                 bool grey) {
  const size_t stride = 3 * (size_t)width;
  uint8_t *px = malloc(8 * stride);
  int last_dc[3] = {0};
  for (unsigned y = 0; px && y < height; y += 8) {
    const unsigned rows = height - y < 8 ? height - y : 8;
    for (unsigned r = 0; r < rows; r++) {
      brj_page_rgb(page, y + r, 0, width, px + r * stride);
      to_ycc(px + r * stride, width, grey);
    }
    for (unsigned x = 0; x < width; x += 16)
      for (int b = 0; b < 4; b++) { // two of brightness, one per colour
        const int c = b < 2 ? 0 : b - 1;
        const unsigned step = c ? 2 : 1, left = x + (b == 1 ? 8 : 0);
        int v[64];
        for (unsigned i = 0; i < 64; i++) {
          const unsigned k = i < 8 * rows ? i : 8 * rows - 1;
          unsigned sx = left + k % 8 * step, sy = k / 8;
          if (sx >= width) // the last sample there is
            sx = left < width ? left + (width - 1 - left) / step * step : 0;
          v[i] = left < width ? px[sy * stride + 3 * sx + (unsigned)c] - 128 : 0;
        }
        put_block(j, v, c > 0, &last_dc[c]);
      }
  }
  bool ok = px != NULL;
  free(px);
  return ok;
}

static void page_header(jpeg_t *j, const brj_hbp_settings_t *s) {
  uint8_t h[64] = {0x1B, 0x7C, 2, 0, 12};
  size_t n = 5;
  // As for dots, but for 03 06.
  const bool six = s->R[0] == 3 && s->R[1] == 6;
  h[n++] = 'R', h[n++] = s->R[0], h[n++] = six ? 4 : s->R[1];
  h[n++] = 'q', h[n++] = 2, h[n++] = 2;
  h[n++] = 'p';
  h[n++] = (uint8_t)s->src_width, h[n++] = (uint8_t)(s->src_width >> 8);
  h[n++] = (uint8_t)s->src_height, h[n++] = (uint8_t)(s->src_height >> 8);
  h[n++] = 'I', h[n++] = s->grey ? '0' : '1';
  h[n++] = 'D', h[n++] = s->D;
  h[n++] = 'N', h[n++] = 4, h[n++] = s->thickness;
  h[n++] = 'N', h[n++] = 5, h[n++] = s->hbp_media;
  h[n++] = 'T', h[n++] = 1;
  h[n++] = 's', h[n++] = s->layout.size_code;
  if (s->layout.custom_width) {
    h[n++] = (uint8_t)s->layout.custom_width;
    h[n++] = (uint8_t)(s->layout.custom_width >> 8);
  }
  h[n++] = 'S';
  for (int i = 0; i < 4; i++)
    h[n++] = (uint8_t)s->layout.S[i], h[n++] = (uint8_t)(s->layout.S[i] >> 8);
  // The printer mixes the colours itself.
  h[n++] = 'h';
  h[n++] = (uint8_t)((s->colors == BRJ_COLORS_NONE    ? 4
                      : s->colors == BRJ_COLORS_VIVID ? 2
                                                      : 0) |
                     (s->slow_drying ? 1 : 0));
  h[n++] = 'y', h[n++] = 0;
  h[n++] = 'Y', h[n++] = 0, h[n++] = 0;
  h[n++] = 'X', h[n++] = 0, h[n++] = 0;
  out(j, h, n);
}

bool brj_hbp_jpeg_page(const brj_hbp_settings_t *s, const brj_page_t *page,
                       brj_write_fn fn, void *ctx, size_t *len) {
  jpeg_t *j = calloc(1, sizeof *j);
  brj_page_t *changed = NULL;
  bool ok = j && brj_filter_page(s, page, &changed);
  if (ok) {
    j->fn = fn;
    j->ctx = ctx;
    j->ok = true;
    j->free_bits = 8;
    page_header(j, s);
    file_header(j, s->src_width, s->src_height);
    ok = scan(j, changed ? changed : page, s->src_width, s->src_height, s->grey);
    unsigned rest = j->free_bits < 8;
    if (BUFFER - j->used < 2 + rest)
      send_block(j);
    if (rest)
      add(j, &j->byte, 1);
    add(j, (uint8_t[]){0xFF, 0xD9}, 2);
    send_block(j);
    out(j, (uint8_t[]){'G', 0, 0, 0xFF}, 4);
    ok = ok && j->ok;
    *len = j->len;
  }
  brj_page_free(changed);
  free(j);
  return ok;
}
