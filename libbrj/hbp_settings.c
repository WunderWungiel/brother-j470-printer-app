// SPDX-License-Identifier: GPL-3.0-or-later
// Option resolution for native HBP printing. Rules and values come from
// docs/protocol/hbp.md §2 (valid combinations), §4.2 (header) and §7
// (layout tables). The rule order is the order of the checks in
// brj_hbp_resolve, pinned by tests/test_hbp_settings.c.
#include "hbp_settings.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static void warn(brj_hbp_settings_t *s, const char *fmt, ...) {
  size_t len = strlen(s->warning);
  if (len >= sizeof(s->warning) - 1)
    return;
  if (len)
    s->warning[len++] = ' ';
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(s->warning + len, sizeof(s->warning) - len, fmt, ap);
  va_end(ap);
}

static void set_err(char *err, size_t errlen, const char *fmt, const char *v) {
  if (err && errlen)
    snprintf(err, errlen, fmt, v);
}

bool brj_hbp_resolve(const brj_model_t *m, const brj_hbp_request_t *rq,
                     brj_hbp_settings_t *out, char *err, size_t errlen) {
  if (err && errlen)
    err[0] = '\0';
  if (!m || !rq || !out) {
    set_err(err, errlen, "%s", "invalid arguments");
    return false;
  }
  brj_hbp_settings_t *s = out;
  memset(s, 0, sizeof(*s));

  // 1. Size.
  const char *media = rq->media ? rq->media : "iso_a4_210x297mm";
  s->size = brj_model_find_size(m, media);
  if (!s->size) {
    set_err(err, errlen, "unsupported media size %s", media);
    return false;
  }
  if (!s->size->hbp.valid) {
    set_err(err, errlen, "no HBP layout measured for %s", media);
    return false;
  }

  // 2. Type.
  s->type = brj_model_find_type(m, rq->media_type);
  if (!s->type) {
    if (rq->media_type)
      warn(s, "unknown media type %s; printing as plain paper.", rq->media_type);
    s->type = brj_model_find_type(m, "stationery");
  }
  // Envelopes have no measured HQ layout (hbp.md §7.1): print them plain.
  if (s->type->hq && s->size->envelope && !s->size->hbp.feed_total_hq) {
    warn(s, "%s is not supported on an envelope; printing as plain paper.",
         s->type->pwg);
    s->type = brj_model_find_type(m, "stationery");
  }

  // 3. Photographic quality.
  if (rq->photographic && !s->type->hq)
    warn(s, "photographic quality needs photo or inkjet paper; using normal quality.");

  // 4. Mode.
  s->mode = s->type->hq ? BRJ_HBP_HQ : BRJ_HBP_PLAIN;

  // 5. Borderless.
  if (rq->borderless) {
    if (!s->size->borderless || !s->size->hbp_borderless.valid)
      warn(s, "%s can't print borderless; printing with borders.", s->size->pwg_name);
    else if (!s->type->borderless_ok)
      warn(s, "%s can't print borderless; printing with borders.", s->type->pwg);
    else
      s->borderless = true;
  }
  s->layout = s->borderless ? &s->size->hbp_borderless : &s->size->hbp;

  // 6. Duplex.
  bool long_edge = rq->sides && strcmp(rq->sides, "two-sided-long-edge") == 0;
  bool short_edge = rq->sides && strcmp(rq->sides, "two-sided-short-edge") == 0;
  if (long_edge || short_edge) {
    if (!s->type->duplex_ok)
      warn(s, "two-sided printing needs plain paper; printing one-sided.");
    else if (s->size->envelope)
      warn(s, "two-sided printing is not possible on envelopes; printing one-sided.");
    else if (!s->size->duplex_ok || s->borderless)
      warn(s, "two-sided printing is not possible on %s%s; printing one-sided.",
           s->size->pwg_name, s->borderless ? " borderless" : "");
    else
      s->duplex = long_edge ? BRJ_DUPLEX_LONG : BRJ_DUPLEX_SHORT;
  }

  // 7. Thickness and media code.
  s->thickness = s->size->envelope ? 4 : s->type->thickness;
  s->hbp_media = s->type->hbp_media;

  if (s->mode == BRJ_HBP_PLAIN) {
    // 8. Plain mode.
    bool wide = s->borderless || s->size->envelope;
    s->color = rq->color;
    s->R[0] = 0x02, s->R[1] = 0x01;
    s->US[0] = 0x02, s->US[1] = 0x01, s->US[2] = 0x00, s->US[3] = 0x51;
    s->I = rq->color ? 0x41 : 0x40;
    s->P[0] = 0x80, s->P[1] = wide ? 0x00 : 0x01, s->P[2] = 0xD1;
    s->rows_per_pass = wide ? 210 : 209;
    s->pass_feed = wide ? 16800 : 16720;
    s->feed_total = s->layout->feed_total;
    s->x_dpi = 600, s->y_dpi = 300, s->bits = 4, s->levels = 4;
    s->width_px = s->layout->width_px;
  } else {
    // 9. HQ mode. Mono is composite CMY in an HQ colour stream (§7.5).
    bool transparency = s->type->hbp_media == 4;
    s->color = true;
    s->R[0] = 0x03, s->R[1] = transparency ? 0x04 : 0x06;
    s->US[0] = 0x00, s->US[1] = 0x01, s->US[2] = 0x00, s->US[3] = 0x53;
    s->I = 0x31;
    s->P[0] = 0x80;
    s->P[1] = s->borderless ? 0x00 : 0x07;
    s->P[2] = s->borderless ? 0xCA : 0xD1;
    s->rows_per_pass = 203;
    s->pass_feed = 2030;
    s->feed_total = s->layout->feed_total_hq;
    s->x_dpi = 1200, s->y_dpi = 2400, s->bits = 2, s->levels = 3;
    s->width_px = 2 * s->layout->width_px;
  }

  // 10-12.
  s->use_k = s->mode == BRJ_HBP_PLAIN;
  s->exact = s->use_k && !rq->printer_colors;
  if (s->exact && s->duplex != BRJ_DUPLEX_NONE && !s->color) {
    // Brother's driver mixes two-sided greys from all four inks (§7.7).
    s->color = s->grey = true;
    s->I = 0x41;
  }
  s->bidir = true; // also for high quality, which Windows prints like normal
  s->ink_scale = 1.0f;
  if (rq->quality == IPP_QUALITY_DRAFT)
    s->ink_scale *= 0.8f;
  if (rq->ink_save)
    s->ink_scale *= 0.7f;
  return true;
}
