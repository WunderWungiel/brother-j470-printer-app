// SPDX-License-Identifier: GPL-3.0-or-later
// HBP stream writer. Stream grammar: docs/protocol/hbp.md §4; tests:
// tests/test_hbp_writer.c and tests/tools/test_windows_exact.py.
#include "hbp_writer.h"

#include "hbp_direction.h"

#include <stdlib.h>
#include <string.h>

#define OBUF_SIZE 65536u

struct brj_hbp_writer_s {
  const brj_hbp_settings_t *s;
  brj_write_fn fn;
  void *ctx;
  bool failed, in_page;
  brj_passes_t *passes;
  brj_direction_t *dir; // NULL: no direction byte before passes
  unsigned row, max_rows, band_rows, next_band; // data rows
  unsigned short_first; // rows of the first band when it is the short one
  size_t bytes, release; // of this page
  uint8_t obuf[OBUF_SIZE];
  size_t olen;
};

static bool flush_out(brj_hbp_writer_t *w) {
  if (w->failed)
    return false;
  if (w->olen && !w->fn(w->ctx, w->obuf, w->olen))
    w->failed = true;
  w->olen = 0;
  return !w->failed;
}

static bool put(void *ctx, const void *buf, size_t len) {
  brj_hbp_writer_t *w = ctx;
  if (w->failed)
    return false;
  w->bytes += len;
  if (w->olen + len > OBUF_SIZE && !flush_out(w))
    return false;
  if (len > OBUF_SIZE) {
    if (!w->fn(w->ctx, buf, len))
      w->failed = true;
    return !w->failed;
  }
  memcpy(w->obuf + w->olen, buf, len);
  w->olen += len;
  return true;
}

static const uint8_t esc_bar[] = {0x1B, 0x7C, 0x01, 0x00, 0x0C};
static const uint8_t esc_at[] = {0x1B, 0x40};

bool brj_hbp_write_prologue(brj_write_fn fn, void *ctx, bool jpeg) {
  static const uint8_t z[4608], esc_bar_jpeg[] = {0x1B, 0x7C, 0x02, 0x00, 0x0C};
  return fn && fn(ctx, z, sizeof z) &&
         fn(ctx, jpeg ? esc_bar_jpeg : esc_bar, sizeof esc_bar) &&
         fn(ctx, esc_at, sizeof esc_at);
}

bool brj_hbp_write_epilogue(brj_write_fn fn, void *ctx) {
  return fn && fn(ctx, esc_at, sizeof esc_at);
}

static bool direction(void *ctx, unsigned rows) {
  return brj_direction_take(((brj_hbp_writer_t *)ctx)->dir, rows);
}

static void release(void *ctx) {
  brj_hbp_writer_t *w = ctx;
  w->release = w->bytes;
}

brj_hbp_writer_t *brj_hbp_writer_new(const brj_hbp_settings_t *s,
                                     brj_write_fn fn, void *ctx) {
  if (!s || !fn || !s->layout.valid || !s->passes ||
      !s->band_lines)
    return NULL;
  brj_hbp_writer_t *w = calloc(1, sizeof *w);
  if (!w)
    return NULL;
  w->s = s;
  w->fn = fn;
  w->ctx = ctx;
  w->max_rows = s->src_height * s->y_dpi / s->src_dpi;
  w->band_rows = s->band_lines * s->y_dpi / s->src_dpi;
  if (s->direction_rule) {
    w->dir = malloc(sizeof *w->dir);
    if (!w->dir) {
      free(w);
      return NULL;
    }
  }
  brj_passes_out_t out = {put, w->dir ? direction : NULL, release, w};
  w->passes = brj_passes_new(s->passes, s->color ? 4 : 1, s->bits, s->row_bytes,
                             24000 / s->src_dpi * s->src_height, &out);
  if (!w->passes) {
    brj_hbp_writer_free(w);
    return NULL;
  }
  return w;
}

void brj_hbp_writer_free(brj_hbp_writer_t *w) {
  if (!w)
    return;
  brj_passes_free(w->passes);
  free(w->dir);
  free(w);
}

bool brj_hbp_writer_page_begin(brj_hbp_writer_t *w, int side, bool turned) {
  if (!w || w->failed || side < 0 || side > 2)
    return false;
  const brj_hbp_settings_t *s = w->s;
  w->row = 0;
  w->bytes = w->release = 0;
  if (w->dir)
    brj_direction_init(w->dir, s->src_width,
                       s->duplex != BRJ_DUPLEX_NONE || s->slow_drying);
  int16_t S[4];
  memcpy(S, s->layout.S, sizeof S);
  if (turned) {
    S[0] = s->layout.S[1];
    S[1] = s->layout.S[0];
    // The padding that fills the last byte is on the left now.
    S[2] = (int16_t)(S[2] - (int)((8 - s->src_width % 8) % 8 * 600 / s->src_dpi));
  }
  uint8_t h[64];
  size_t n = 0;
  h[n++] = 'R', h[n++] = s->R[0], h[n++] = s->R[1];
  h[n++] = 'I', h[n++] = s->I;
  h[n++] = 'M', h[n++] = 0x08;
  h[n++] = 'D', h[n++] = s->D;
  h[n++] = 'N', h[n++] = 4, h[n++] = s->thickness;
  h[n++] = 'N', h[n++] = 5, h[n++] = s->hbp_media;
  h[n++] = 'P', h[n++] = s->P[0], h[n++] = s->P[1], h[n++] = s->P[2];
  h[n++] = 'T', h[n++] = 0x01;
  h[n++] = 's', h[n++] = s->layout.size_code;
  if (s->layout.custom_width) {
    h[n++] = (uint8_t)s->layout.custom_width;
    h[n++] = (uint8_t)(s->layout.custom_width >> 8);
  }
  h[n++] = 'S';
  for (int i = 0; i < 4; i++) {
    uint16_t v = (uint16_t)S[i];
    h[n++] = (uint8_t)(v & 0xFF), h[n++] = (uint8_t)(v >> 8);
  }
  if (side) {
    h[n++] = '2', h[n++] = 'S', h[n++] = (uint8_t)s->duplex_mode;
    h[n++] = '2', h[n++] = 'R', h[n++] = (uint8_t)side;
  }
  h[n++] = 'y', h[n++] = 0;
  h[n++] = 'U', h[n++] = 'S', h[n++] = 4, h[n++] = 0;
  memcpy(h + n, s->US, 4);
  n += 4;
  h[n++] = 'Y', h[n++] = 0, h[n++] = 0;
  h[n++] = 'X', h[n++] = 0, h[n++] = 0;
  // Every band starts with a marker. A turned page starts with its last band,
  // the short one.
  w->next_band = 0;
  if (turned && w->max_rows % w->band_rows)
    w->short_first = w->max_rows % w->band_rows;
  else
    w->short_first = 0;
  w->in_page = put(w, esc_bar, sizeof esc_bar) && put(w, h, n) &&
               brj_passes_page_begin(w->passes);
  return w->in_page;
}

static bool data_row(brj_hbp_writer_t *w, const uint8_t *const *planes,
                     const brj_ink_row_t *ink) {
  if (w->row == w->next_band) {
    put(w, (uint8_t[]){'I', w->s->I}, 2);
    w->next_band += w->row || !w->short_first ? w->band_rows : w->short_first;
  }
  w->row++;
  if (w->dir && ink)
    brj_direction_row(w->dir, ink,
                      brj_passes_nozzle(w->passes, 0) == w->s->passes->first);
  if (!brj_passes_row(w->passes, planes))
    w->failed = true;
  return !w->failed;
}

bool brj_hbp_writer_row(brj_hbp_writer_t *w, const uint8_t *const *planes,
                        const brj_ink_row_t *ink) {
  if (!w || w->failed || !w->in_page)
    return false;
  return w->row >= w->max_rows || data_row(w, planes, ink);
}

unsigned brj_hbp_writer_next_nozzle(const brj_hbp_writer_t *w) {
  return w && w->in_page ? brj_passes_nozzle(w->passes, 0) : 0;
}

bool brj_hbp_writer_page_end(brj_hbp_writer_t *w, brj_hbp_page_info_t *info) {
  if (!w || w->failed || !w->in_page)
    return false;
  w->in_page = false;
  while (w->row < w->max_rows)
    if (!data_row(w, NULL, NULL))
      return false;
  if (!brj_passes_page_end(w->passes) || !flush_out(w))
    return w->failed = true, false;
  if (info)
    *info = (brj_hbp_page_info_t){w->bytes, w->release};
  return true;
}
