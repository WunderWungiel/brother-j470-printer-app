// Page assembly and decoding (scan.md §4). Chunks are kept compressed: the
// JPEG stream as one buffer, RLENGTH rows as received plus an index. Rows are
// decoded one at a time in brj_scan_page_rows.
#include "scan_page.h"

#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <jpeglib.h>

typedef struct {
  size_t off, len;
  bool packed;
} row_ref_t;

struct brj_scan_page_priv_s {
  uint8_t *data; // JPEG stream, or the RLENGTH rows back to back
  size_t len, cap;
  row_ref_t *rows;
  size_t nrows, rows_cap;
  unsigned last_rows_done;
};

size_t brj_packbits_decode(const uint8_t *src, size_t n, uint8_t *dst, size_t cap) {
  size_t i = 0, o = 0;
  while (i < n && o < cap) {
    uint8_t c = src[i++];
    if (c < 128) {
      size_t k = (size_t)c + 1;
      if (k > n - i)
        k = n - i;
      if (k > cap - o)
        k = cap - o;
      memcpy(dst + o, src + i, k);
      o += k;
      i += (size_t)c + 1;
    } else if (c > 128) {
      if (i >= n)
        break;
      size_t k = 257 - (size_t)c;
      if (k > cap - o)
        k = cap - o;
      memset(dst + o, src[i++], k);
      o += k;
    }
  }
  return o;
}

brj_scan_page_t *brj_scan_page_new(unsigned number, brj_scan_mode_t m, int dpi,
                                   const brj_scan_px_area_t *a, bool from_adf) {
  if (a->x2 <= a->x1 || a->y2 <= a->y1 || a->x1 < 0 || a->y1 < 0)
    return NULL;
  brj_scan_page_t *pg = calloc(1, sizeof *pg);
  if (!pg)
    return NULL;
  pg->priv = calloc(1, sizeof *pg->priv);
  if (!pg->priv) {
    free(pg);
    return NULL;
  }
  pg->number = number;
  pg->mode = m;
  pg->dpi = dpi;
  pg->from_adf = from_adf;
  pg->width = (unsigned)(a->x2 - a->x1);
  pg->req_height = (unsigned)(a->y2 - a->y1);
  switch (m) {
  case BRJ_SCAN_COLOR: pg->row_bytes = 3 * (size_t)pg->width; break;
  case BRJ_SCAN_GRAY: pg->row_bytes = pg->width; break;
  case BRJ_SCAN_LINEART: pg->row_bytes = (pg->width + 7) / 8; break;
  }
  return pg;
}

#define JPEG_SLACK ((size_t)1 << 20)

static bool append(brj_scan_page_priv_t *p, const uint8_t *src, size_t n) {
  if (n > p->cap - p->len) {
    size_t cap = p->cap ? p->cap : 65536;
    while (n > cap - p->len)
      cap *= 2;
    uint8_t *d = realloc(p->data, cap);
    if (!d)
      return false;
    p->data = d;
    p->cap = cap;
  }
  if (n)
    memcpy(p->data + p->len, src, n);
  p->len += n;
  return true;
}

bool brj_scan_page_add(brj_scan_page_t *pg, const brj_scan_chunk_t *c) {
  brj_scan_page_priv_t *p = pg->priv;
  if (c->page != pg->number)
    return false;
  if (pg->mode == BRJ_SCAN_COLOR) {
    // Bound the store: a JPEG never outgrows the raw page, plus slack.
    size_t max = pg->row_bytes * pg->req_height + JPEG_SLACK;
    if (c->kind != BRJ_CHUNK_JPEG || c->len > max - p->len || !append(p, c->payload, c->len))
      return false;
    p->last_rows_done = c->rows_done;
    return true;
  }
  if (c->kind != BRJ_CHUNK_ROW && c->kind != BRJ_CHUNK_RAW_ROW)
    return false;
  if (p->nrows >= pg->req_height) // more rows than asked for
    return false;
  if (p->nrows == p->rows_cap) {
    size_t cap = p->rows_cap ? 2 * p->rows_cap : 1024;
    row_ref_t *r = realloc(p->rows, cap * sizeof *r);
    if (!r)
      return false;
    p->rows = r;
    p->rows_cap = cap;
  }
  size_t off = p->len;
  if (!append(p, c->payload, c->len))
    return false;
  p->rows[p->nrows++] = (row_ref_t){off, c->len, c->kind == BRJ_CHUNK_ROW};
  return true;
}

// --- libjpeg glue: errors longjmp, warnings are silent ---

typedef struct {
  struct jpeg_error_mgr pub;
  jmp_buf jb;
} jerr_t;

static void jerr_exit(j_common_ptr ci) {
  jerr_t *e = (jerr_t *)ci->err;
  longjmp(e->jb, 1);
}

static void jerr_emit(j_common_ptr ci, int level) {
  (void)ci;
  (void)level;
}

static void jerr_init(struct jpeg_decompress_struct *di, jerr_t *e) {
  di->err = jpeg_std_error(&e->pub);
  e->pub.error_exit = jerr_exit;
  e->pub.emit_message = jerr_emit;
}

// SOF dimensions of buf; false if the header does not parse.
static bool jpeg_dims(const uint8_t *buf, size_t len, unsigned *w, unsigned *h) {
  struct jpeg_decompress_struct di;
  jerr_t e;
  jerr_init(&di, &e);
  jpeg_create_decompress(&di);
  if (setjmp(e.jb)) {
    jpeg_destroy_decompress(&di);
    return false;
  }
  jpeg_mem_src(&di, buf, (unsigned long)len);
  jpeg_read_header(&di, TRUE);
  *w = di.image_width;
  *h = di.image_height;
  jpeg_destroy_decompress(&di);
  return true;
}

void brj_scan_page_finish(brj_scan_page_t *pg) {
  brj_scan_page_priv_t *p = pg->priv;
  size_t sent = pg->mode == BRJ_SCAN_COLOR ? p->last_rows_done : p->nrows;
  pg->rows_sent = sent < pg->req_height ? (unsigned)sent : pg->req_height;
  pg->height = pg->from_adf ? pg->rows_sent : pg->req_height;
  pg->jpeg_intact = false;
  if (pg->mode == BRJ_SCAN_COLOR) {
    pg->jpeg = p->data;
    pg->jpeg_len = p->len;
    unsigned w, h;
    pg->jpeg_intact = p->len > 0 && pg->rows_sent == pg->req_height &&
                      jpeg_dims(p->data, p->len, &w, &h) && w == pg->width &&
                      h == pg->req_height;
  }
}

void brj_scan_page_free(brj_scan_page_t *pg) {
  if (!pg)
    return;
  free(pg->priv->data);
  free(pg->priv->rows);
  free(pg->priv);
  free(pg);
}

// --- row streaming ---

static uint8_t white_byte(const brj_scan_page_t *pg) {
  return pg->mode == BRJ_SCAN_LINEART ? 0x00 : 0xff;
}

// Rows [from, height) as white.
static bool white_rows(const brj_scan_page_t *pg, unsigned from, uint8_t *row,
                       brj_scan_row_fn fn, void *ctx) {
  memset(row, white_byte(pg), pg->row_bytes);
  for (unsigned y = from; y < pg->height; y++)
    if (!fn(ctx, row))
      return false;
  return true;
}

static bool rlength_rows(const brj_scan_page_t *pg, uint8_t *row, brj_scan_row_fn fn,
                         void *ctx) {
  const brj_scan_page_priv_t *p = pg->priv;
  unsigned n = pg->rows_sent < pg->height ? pg->rows_sent : pg->height;
  for (unsigned y = 0; y < n; y++) {
    const row_ref_t *r = &p->rows[y];
    const uint8_t *src = p->data + r->off;
    size_t got;
    if (r->packed) {
      got = brj_packbits_decode(src, r->len, row, pg->row_bytes);
    } else {
      got = r->len < pg->row_bytes ? r->len : pg->row_bytes;
      memcpy(row, src, got);
    }
    memset(row + got, white_byte(pg), pg->row_bytes - got);
    if (!fn(ctx, row))
      return false;
  }
  return white_rows(pg, n, row, fn, ctx);
}

// Decodes rows [0, min(rows_sent, height)) and never reads further, so
// libjpeg's grey fill past the data never shows (scan.md §4.3).
// 1: done, 0: fn stopped, -1: decode error (err set).
static int jpeg_rows(const brj_scan_page_t *pg, uint8_t *row, brj_scan_row_fn fn, void *ctx,
                     char *err, size_t errlen) {
  struct jpeg_decompress_struct di;
  jerr_t e;
  volatile unsigned y = 0;
  unsigned n = pg->rows_sent < pg->height ? pg->rows_sent : pg->height;
  jerr_init(&di, &e);
  jpeg_create_decompress(&di);
  if (setjmp(e.jb)) {
    char msg[JMSG_LENGTH_MAX];
    e.pub.format_message((j_common_ptr)&di, msg);
    snprintf(err, errlen, "page %u: JPEG decode failed at row %u: %s", pg->number, y, msg);
    jpeg_destroy_decompress(&di);
    return -1;
  }
  jpeg_mem_src(&di, pg->jpeg, (unsigned long)pg->jpeg_len);
  jpeg_read_header(&di, TRUE);
  if (di.image_width != pg->width) {
    snprintf(err, errlen, "page %u: JPEG width %u, expected %u", pg->number,
             (unsigned)di.image_width, pg->width);
    jpeg_destroy_decompress(&di);
    return -1;
  }
  di.out_color_space = JCS_RGB;
  jpeg_start_decompress(&di);
  if (n > di.output_height)
    n = di.output_height;
  for (; y < n; y++) {
    JSAMPROW rp = row;
    if (jpeg_read_scanlines(&di, &rp, 1) != 1) {
      snprintf(err, errlen, "page %u: JPEG data ended at row %u", pg->number, y);
      jpeg_destroy_decompress(&di);
      return -1;
    }
    if (!fn(ctx, row)) {
      jpeg_destroy_decompress(&di);
      return 0;
    }
  }
  jpeg_destroy_decompress(&di); // abort: rows past n stay unread
  return white_rows(pg, n, row, fn, ctx) ? 1 : 0;
}

bool brj_scan_page_rows(const brj_scan_page_t *pg, brj_scan_row_fn fn, void *ctx,
                        char *err, size_t errlen) {
  if (errlen)
    err[0] = '\0';
  uint8_t *row = malloc(pg->row_bytes ? pg->row_bytes : 1);
  if (!row) {
    snprintf(err, errlen, "out of memory");
    return false;
  }
  bool ok;
  if (pg->mode == BRJ_SCAN_COLOR) {
    if (pg->rows_sent == 0 || pg->height == 0)
      ok = white_rows(pg, 0, row, fn, ctx);
    else
      ok = jpeg_rows(pg, row, fn, ctx, err, errlen) == 1;
  } else {
    ok = rlength_rows(pg, row, fn, ctx);
  }
  free(row);
  return ok;
}
