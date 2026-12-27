// SPDX-License-Identifier: GPL-3.0-or-later
// Page assembly and decoding (scan.md §4). Chunks are kept compressed: the
// JPEG stream as one buffer, RLENGTH rows as received plus an index. Rows are
// decoded one at a time in brj_scan_page_rows.
#include "scan_page.h"

#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <jpeglib.h>
#include <jerror.h> // JWRN_HIT_MARKER and the other warning codes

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
  brj_scan_layout_t layout;
  unsigned src_width;   // columns the device sends
  size_t src_row_bytes; // one decoded row from the device
  bool toned;
  uint8_t tone[256];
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

static size_t row_size(brj_scan_mode_t m, unsigned width) {
  switch (m) {
  case BRJ_SCAN_COLOR: return 3 * (size_t)width;
  case BRJ_SCAN_GRAY: return width;
  default: return ((size_t)width + 7) / 8;
  }
}

brj_scan_page_t *brj_scan_page_new(unsigned number, brj_scan_mode_t m, int dpi,
                                   const brj_scan_px_area_t *a, bool from_adf) {
  int w = a->x2 - a->x1;
  brj_scan_layout_t l = {.a = *a, .width = w, .height = a->y2 - a->y1, .used = w,
                         .crop = from_adf};
  return brj_scan_page_new_layout(number, m, dpi, &l, NULL, from_adf);
}

brj_scan_page_t *brj_scan_page_new_layout(unsigned number, brj_scan_mode_t m, int dpi,
                                          const brj_scan_layout_t *l, const uint8_t *tone,
                                          bool from_adf) {
  const brj_scan_px_area_t *a = &l->a;
  if (a->x2 <= a->x1 || a->y2 <= a->y1 || a->x1 < 0 || a->y1 < 0 || l->width < 1 ||
      l->height < 1 || l->left < 0 || l->top < 0 || l->used < 1 || l->used > a->x2 - a->x1 ||
      l->used > l->width - l->left || (m == BRJ_SCAN_LINEART && l->left % 8))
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
  pg->width = (unsigned)l->width;
  pg->req_height = (unsigned)(a->y2 - a->y1);
  pg->row_bytes = row_size(m, pg->width);
  pg->priv->layout = *l;
  pg->priv->src_width = (unsigned)(a->x2 - a->x1);
  pg->priv->src_row_bytes = row_size(m, pg->priv->src_width);
  if (tone) {
    pg->priv->toned = true;
    memcpy(pg->priv->tone, tone, sizeof pg->priv->tone);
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
    size_t max = p->src_row_bytes * pg->req_height + JPEG_SLACK;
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
  int warnings;
  bool bad; // a warning other than the tolerated terminal short-image one
  char warning[JMSG_LENGTH_MAX];
} jerr_t;

static void jerr_exit(j_common_ptr ci) {
  jerr_t *e = (jerr_t *)ci->err;
  longjmp(e->jb, 1);
}

static void jerr_emit(j_common_ptr ci, int level) {
  if (level >= 0)
    return;
  jerr_t *e = (jerr_t *)ci->err;
  e->warnings++;
  // The delivered page may keep its last warning, so an earlier warning must
  // not be masked by the tolerated terminal one.
  if (e->pub.msg_code != JWRN_HIT_MARKER)
    e->bad = true;
  e->pub.format_message(ci, e->warning);
}

static void jerr_init(struct jpeg_decompress_struct *di, jerr_t *e) {
  di->err = jpeg_std_error(&e->pub);
  e->pub.error_exit = jerr_exit;
  e->pub.emit_message = jerr_emit;
  e->warnings = 0;
  e->bad = false;
  e->warning[0] = '\0';
}

// Checks a colour page before it can reach a sink: header, requested geometry,
// EOI, and at least `rows` decodable rows. Decoding is streaming (one row of
// storage) and warnings are inspected. A full-height claim must decode without
// a warning, or libjpeg has synthesized rows we would otherwise deliver. A
// cropped ADF page keeps only the rows below the device's counter, where the
// documented terminal "premature end of data segment" warning is harmless.
static bool jpeg_validate(const brj_scan_page_t *pg, unsigned rows, bool *intact) {
  *intact = false;
  if (!pg->jpeg || pg->jpeg_len < 4 || rows == 0 ||
      pg->jpeg[pg->jpeg_len - 2] != 0xff || pg->jpeg[pg->jpeg_len - 1] != 0xd9)
    return false;

  struct jpeg_decompress_struct di;
  jerr_t e;
  // Read after a longjmp from the libjpeg error handler, so both must be
  // volatile or their values are indeterminate (C17 7.13.2.1).
  uint8_t *volatile row = NULL;
  volatile bool ok = false;
  jerr_init(&di, &e);
  jpeg_create_decompress(&di);
  if (setjmp(e.jb))
    goto done;
  jpeg_mem_src(&di, pg->jpeg, (unsigned long)pg->jpeg_len);
  jpeg_read_header(&di, TRUE);
  // scan.md §4.1: SOF dimensions equal the requested A extent.
  if (di.image_width != pg->priv->src_width || di.image_height != pg->req_height ||
      rows > di.image_height)
    goto done;
  di.out_color_space = JCS_RGB;
  jpeg_start_decompress(&di);
  // Scan has no out-of-memory error code, so a failed row allocation is
  // reported as an invalid page: rare, and never delivered half-valid.
  row = malloc(pg->priv->src_row_bytes);
  if (!row)
    goto done;
  for (unsigned y = 0; y < rows; y++) {
    JSAMPROW rp = row;
    if (jpeg_read_scanlines(&di, &rp, 1) != 1)
      goto done;
  }
  if (e.warnings) {
    // Only the ADF terminal short-image warning is tolerated, and only below
    // the requested height; any warning on a full-height claim means rows
    // were synthesized. An earlier warning must not be masked by the last.
    if (rows == pg->req_height || e.bad ||
        !strstr(e.warning, "premature end of data segment"))
      goto done;
  }
  *intact = rows == pg->req_height && e.warnings == 0;
  ok = true;
done:
  free(row);
  jpeg_destroy_decompress(&di);
  return ok;
}

// RLENGTH: every row chunk must decode to at least one sample. An empty raw
// row or a PackBits row of no-ops has nothing to deliver.
static bool rows_have_data(const brj_scan_page_t *pg) {
  const brj_scan_page_priv_t *p = pg->priv;
  if (p->nrows == 0)
    return false;
  // Scan has no out-of-memory error code, so a failed row allocation is
  // reported as an invalid page: rare, and never delivered half-valid.
  uint8_t *row = malloc(p->src_row_bytes);
  if (!row)
    return false;
  bool ok = true;
  for (size_t i = 0; i < p->nrows && ok; i++) {
    const row_ref_t *r = &p->rows[i];
    size_t got;
    if (r->packed)
      got = brj_packbits_decode(p->data + r->off, r->len, row, p->src_row_bytes);
    else
      got = r->len < p->src_row_bytes ? r->len : p->src_row_bytes;
    if (got == 0)
      ok = false;
  }
  free(row);
  return ok;
}

bool brj_scan_page_finish(brj_scan_page_t *pg) {
  brj_scan_page_priv_t *p = pg->priv;
  size_t sent = pg->mode == BRJ_SCAN_COLOR ? p->last_rows_done : p->nrows;
  pg->rows_sent = sent < pg->req_height ? (unsigned)sent : pg->req_height;
  pg->height = p->layout.crop ? pg->rows_sent : (unsigned)p->layout.height;
  pg->jpeg_intact = false;
  if (pg->mode != BRJ_SCAN_COLOR)
    return rows_have_data(pg);
  pg->jpeg = p->data;
  pg->jpeg_len = p->len;
  // The device's row counter can round up one MCU past a sub-area's height
  // (fb-colour-100/200/400-sub all report +1). The page is still the
  // requested size, so cap as before rather than reject that report.
  bool ok = jpeg_validate(pg, pg->rows_sent, &pg->jpeg_intact);
  if (p->toned || p->layout.top || p->layout.left || pg->width != p->src_width ||
      (unsigned)p->layout.used != p->src_width || pg->height != pg->req_height)
    pg->jpeg_intact = false;
  return ok;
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

// The page being streamed: device rows go in, page rows come out.
typedef struct {
  const brj_scan_page_t *pg;
  uint8_t *src; // one device row
  uint8_t *row; // one page row
  unsigned y;   // page rows delivered
  brj_scan_row_fn fn;
  void *ctx;
} sink_t;

// Delivers white rows up to page row `to`.
static bool white_rows(sink_t *s, unsigned to) {
  memset(s->row, white_byte(s->pg), s->pg->row_bytes);
  for (; s->y < to; s->y++)
    if (!s->fn(s->ctx, s->row))
      return false;
  return true;
}

// Device rows that have a place on the page.
static unsigned image_rows(const brj_scan_page_t *pg) {
  unsigned top = (unsigned)pg->priv->layout.top;
  unsigned room = pg->height > top ? pg->height - top : 0;
  return pg->rows_sent < room ? pg->rows_sent : room;
}

// Puts the device row in s->src on the page: margin, tone, unused columns off.
// Only its first `got` bytes came from the device; the rest is white.
static bool place_row(sink_t *s, size_t got) {
  const brj_scan_page_t *pg = s->pg;
  const brj_scan_page_priv_t *p = pg->priv;
  size_t left = row_size(pg->mode, (unsigned)p->layout.left);
  size_t n = row_size(pg->mode, (unsigned)p->layout.used);
  uint8_t *dst = s->row + left;
  if (n > got)
    n = got;
  memset(s->row, white_byte(pg), pg->row_bytes);
  if (p->toned)
    for (size_t i = 0; i < n; i++)
      dst[i] = p->tone[s->src[i]];
  else
    memcpy(dst, s->src, n);
  // The last used column may lie inside a byte.
  size_t last = (size_t)p->layout.used / 8;
  if (pg->mode == BRJ_SCAN_LINEART && p->layout.used % 8 && n > last)
    dst[last] &= (uint8_t)(0xff00 >> (p->layout.used % 8));
  s->y++;
  return s->fn(s->ctx, s->row);
}

static bool rlength_rows(sink_t *s) {
  const brj_scan_page_t *pg = s->pg;
  const brj_scan_page_priv_t *p = pg->priv;
  unsigned n = image_rows(pg);
  for (unsigned y = 0; y < n; y++) {
    const row_ref_t *r = &p->rows[y];
    const uint8_t *in = p->data + r->off;
    size_t got;
    if (r->packed) {
      got = brj_packbits_decode(in, r->len, s->src, p->src_row_bytes);
    } else {
      got = r->len < p->src_row_bytes ? r->len : p->src_row_bytes;
      memcpy(s->src, in, got);
    }
    if (!place_row(s, got))
      return false;
  }
  return true;
}

// Decodes rows [0, min(rows_sent, height)) and never reads further, so
// libjpeg's grey fill past the data never shows (scan.md §4.3).
// 1: done, 0: fn stopped, -1: decode error (err set).
static int jpeg_rows(sink_t *s, char *err, size_t errlen) {
  const brj_scan_page_t *pg = s->pg;
  struct jpeg_decompress_struct di;
  jerr_t e;
  volatile unsigned y = 0;
  unsigned n = image_rows(pg);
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
  if (di.image_width != pg->priv->src_width) {
    snprintf(err, errlen, "page %u: JPEG width %u, expected %u", pg->number,
             (unsigned)di.image_width, pg->priv->src_width);
    jpeg_destroy_decompress(&di);
    return -1;
  }
  di.out_color_space = JCS_RGB;
  jpeg_start_decompress(&di);
  if (n > di.output_height)
    n = di.output_height;
  for (; y < n; y++) {
    JSAMPROW rp = s->src;
    if (jpeg_read_scanlines(&di, &rp, 1) != 1) {
      snprintf(err, errlen, "page %u: JPEG data ended at row %u", pg->number, y);
      jpeg_destroy_decompress(&di);
      return -1;
    }
    if (!place_row(s, pg->priv->src_row_bytes)) {
      jpeg_destroy_decompress(&di);
      return 0;
    }
  }
  jpeg_destroy_decompress(&di); // abort: rows past n stay unread
  return 1;
}

bool brj_scan_page_rows(const brj_scan_page_t *pg, brj_scan_row_fn fn, void *ctx,
                        char *err, size_t errlen) {
  if (errlen)
    err[0] = '\0';
  const brj_scan_page_priv_t *p = pg->priv;
  sink_t s = {.pg = pg, .src = malloc(p->src_row_bytes), .row = malloc(pg->row_bytes),
              .fn = fn, .ctx = ctx};
  bool ok = false;
  if (!s.src || !s.row)
    snprintf(err, errlen, "out of memory");
  else if (white_rows(&s, (unsigned)p->layout.top)) {
    if (pg->mode != BRJ_SCAN_COLOR)
      ok = rlength_rows(&s);
    else
      ok = image_rows(pg) == 0 || jpeg_rows(&s, err, errlen) == 1;
    ok = ok && white_rows(&s, pg->height);
  }
  free(s.src);
  free(s.row);
  return ok;
}
