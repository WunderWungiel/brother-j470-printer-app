// SPDX-License-Identifier: GPL-3.0-or-later
// Option resolution for native HBP printing. Rules and values come from
// docs/protocol/hbp.md §2 (valid combinations), §4.2 (header) and §7
// (layout tables). The rule order is the order of the checks in
// brj_hbp_resolve, pinned by tests/test_hbp_settings.c.
#include "hbp_settings.h"

#include "hbp_band.h"

#include <stdarg.h>
#include <stdio.h>
#include <stddef.h>
#include <stdlib.h>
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

static bool photo_media(const brj_hbp_settings_t *s) {
  return s->hbp_media != 0 && s->hbp_media != 4; // 4: transparency
}

void brj_hbp_set_mode(brj_hbp_settings_t *s, brj_mode_t mode) {
  static const struct {
    uint8_t R[2], US[4];
    uint16_t src_dpi, x_dpi, y_dpi;
    uint8_t bits, levels;
  } modes[] = {
      [BRJ_MODE_DRAFT] = {{2, 1}, {1, 1, 0, 0x52}, 300, 600, 300, 2, 3},
      [BRJ_MODE_NORMAL] = {{2, 1}, {2, 1, 0, 0x51}, 600, 600, 300, 4, 4},
      [BRJ_MODE_PHOTO] = {{3, 3}, {0, 1, 0, 0x53}, 600, 1200, 1200, 2, 3},
      [BRJ_MODE_SMALL] = {{2, 3}, {0, 1, 0, 0x53}, 600, 600, 1200, 2, 3},
      [BRJ_MODE_FINE] = {{3, 4}, {0, 1, 0, 0x53}, 600, 1200, 1200, 2, 3},
      [BRJ_MODE_BEST] = {{3, 6}, {0, 1, 0, 0x53}, 600, 1200, 1200, 2, 3},
  };
  bool envelope = s->size.envelope, photo = photo_media(s);
  s->mode = mode;
  memcpy(s->R, modes[mode].R, sizeof s->R);
  if (mode == BRJ_MODE_FINE && photo)
    s->R[1] = 6;
  memcpy(s->US, modes[mode].US, sizeof s->US);
  s->passes = brj_pass_layout(mode, s->borderless, envelope, photo);
  s->P[0] = 0x80, s->P[1] = s->passes->first, s->P[2] = s->passes->last;
  s->bits = modes[mode].bits, s->levels = modes[mode].levels;
  s->I = (uint8_t)(s->bits << 4 | (s->bits == 2 ? 0x10 : 0) | (s->color ? 1 : 0));
  s->src_dpi = modes[mode].src_dpi;
  s->x_dpi = modes[mode].x_dpi, s->y_dpi = modes[mode].y_dpi;
  s->src_width = s->layout.width_px * s->src_dpi / 600;
  s->src_height = s->layout.height_px * s->src_dpi / 600;
  s->band_lines = brj_band_height(s->src_height);
  unsigned dots = s->x_dpi / s->src_dpi;
  s->width_px = s->src_width * dots;
  s->row_bytes = (size_t)((s->src_width + 7) / 8) * dots * s->bits;
  // Both directions, except where Brother's dialog sets one by default:
  // photo paper, transparencies and Photographic. Envelopes always.
  bool plain = mode == BRJ_MODE_DRAFT || mode == BRJ_MODE_NORMAL;
  s->D = plain && !envelope ? 0x00 : 0xFF;
  s->direction_rule = mode == BRJ_MODE_NORMAL && s->color && !envelope;
}

void brj_hbp_area_origin(const brj_hbp_layout_t *l, unsigned in_w,
                         unsigned in_h, unsigned dpi, int *x, int *y) {
  int dx = 0, dy = 0;
  if (l->page_w) {
    dx = BRJ_BLEED - ((int)l->page_w - (int)(in_w * 600 / dpi));
    dy = BRJ_BLEED - ((int)l->page_h - (int)(in_h * 600 / dpi));
    // Anything else than a page of either size starts at the paper's corner.
    if (dx < 0 || dx > BRJ_BLEED + 8)
      dx = 0;
    if (dy < 0 || dy > BRJ_BLEED + 8)
      dy = 0;
  }
  *x = (l->left_px + dx / 2) * (int)dpi / 600;
  *y = (l->top_px + dy / 2) * (int)dpi / 600;
}

bool brj_hbp_enlarged(const brj_hbp_layout_t *l, unsigned in_w, unsigned in_h,
                      unsigned dpi, unsigned *w, unsigned *h) {
  if (!l->page_w)
    return false;
  // Programs round the paper's size to pixels in different ways.
  const int most = 8;
  if (abs((int)(in_w * 600 / dpi) - ((int)l->page_w - BRJ_BLEED)) > most ||
      abs((int)(in_h * 600 / dpi) - ((int)l->page_h - BRJ_BLEED)) > most)
    return false;
  *w = l->page_w * dpi / 600;
  *h = l->page_h * dpi / 600;
  return true;
}

// Brother's modes by paper and quality (§7.0). Draft, normal and high stand for
// the dialog's Fast, Photographic and Best on glossy paper; on inkjet paper it
// has only Normal and Photographic, on transparencies one quality.
static brj_mode_t choose_mode(const brj_hbp_settings_t *s,
                              const brj_hbp_request_t *rq) {
  bool draft = rq->quality == IPP_QUALITY_DRAFT;
  switch (s->type->paper) {
  case BRJ_PAPER_PLAIN:
    return !s->exact          ? BRJ_MODE_NORMAL
           : rq->photographic ? BRJ_MODE_PHOTO
           : draft && !s->borderless ? BRJ_MODE_DRAFT // Windows has no other
                              : BRJ_MODE_NORMAL;
  case BRJ_PAPER_GLOSSY:
  case BRJ_PAPER_HIGH_GLOSS:
    if (rq->photographic)
      return BRJ_MODE_FINE;
    if (rq->quality == IPP_QUALITY_HIGH)
      return BRJ_MODE_BEST;
    return draft && s->size.photo_sheet ? BRJ_MODE_SMALL : BRJ_MODE_FINE;
  default:
    return BRJ_MODE_FINE;
  }
}

// The dialog's Fast on glossy and Normal on inkjet paper print both ways.
static bool fast_choice(const brj_hbp_settings_t *s, const brj_hbp_request_t *rq) {
  if (rq->photographic)
    return false;
  switch (s->type->paper) {
  case BRJ_PAPER_INKJET:
  case BRJ_PAPER_MATTE:
    return rq->quality != IPP_QUALITY_HIGH;
  case BRJ_PAPER_GLOSSY:
  case BRJ_PAPER_HIGH_GLOSS:
    return rq->quality == IPP_QUALITY_DRAFT;
  default:
    return false;
  }
}

// Where Brother's driver prints both ways whatever the dialog says.
static bool always_both_ways(const brj_hbp_settings_t *s, const brj_hbp_request_t *rq) {
  bool fast = rq->quality == IPP_QUALITY_DRAFT;
  bool glossy = s->type->paper == BRJ_PAPER_GLOSSY || s->type->paper == BRJ_PAPER_HIGH_GLOSS;
  return fast_choice(s, rq) && fast == glossy;
}

const brj_enhance_value_t brj_enhance_values[BRJ_ENHANCE_VALUES] = {
    {"density", 2, offsetof(brj_enhance_t, density)},
    {"white-balance", 2, offsetof(brj_enhance_t, white_balance)},
    {"brightness", 20, offsetof(brj_enhance_t, brightness)},
    {"contrast", 20, offsetof(brj_enhance_t, contrast)},
    {"red", 20, offsetof(brj_enhance_t, red)},
    {"green", 20, offsetof(brj_enhance_t, green)},
    {"blue", 20, offsetof(brj_enhance_t, blue)},
};

bool brj_enhance_set(brj_enhance_t *e, const char *name, const char *value) {
  char *end;
  long n = strtol(value, &end, 10);
  if (end == value || *end)
    return false;
  for (int i = 0; i < BRJ_ENHANCE_VALUES; i++) {
    const brj_enhance_value_t *v = &brj_enhance_values[i];
    if (strcmp(name, v->name) == 0 && n >= -v->most && n <= v->most) {
      *(int *)((char *)e + v->offset) = (int)n;
      return true;
    }
  }
  return false;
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
  const brj_media_size_t *known = brj_model_find_size(m, media);
  bool envelope = rq->media_type && strcmp(rq->media_type, "envelope") == 0;
  if (known)
    s->size = *known;
  else if (!brj_model_custom_size(media, envelope, &s->size)) {
    set_err(err, errlen, "unsupported media size %s", media);
    return false;
  }
  if (!s->size.hbp.valid) {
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
  if (envelope && !s->size.envelope) {
    warn(s, "%s is no envelope; printing as plain paper.", s->size.pwg_name);
    s->type = brj_model_find_type(m, "stationery");
  }
  // Brother's driver knows thick paper only in custom sizes.
  if (known && s->type->paper == BRJ_PAPER_PLAIN && !s->size.envelope)
    s->type = brj_model_find_type(m, "stationery");
  // Brother's dialog offers plain paper only for envelopes.
  if (s->type->paper != BRJ_PAPER_PLAIN && s->size.envelope) {
    warn(s, "%s is not supported on an envelope; printing as plain paper.",
         s->type->pwg);
    s->type = brj_model_find_type(m, "stationery");
  }

  // 3. Photographic quality.
  bool plain = s->type->paper == BRJ_PAPER_PLAIN;
  if (rq->photographic && plain && rq->printer_colors)
    warn(s, "photographic quality needs the Windows colours on plain paper; "
            "using normal quality.");

  // 4. Borderless.
  if (rq->borderless) {
    if (!s->size.borderless || !s->size.hbp_borderless.valid)
      warn(s, "%s can't print borderless; printing with borders.", s->size.pwg_name);
    else if (!s->type->borderless_ok)
      warn(s, "%s can't print borderless; printing with borders.", s->type->pwg);
    else
      s->borderless = true;
  }
  s->layout = s->borderless ? s->size.hbp_borderless : s->size.hbp;

  // 5. Duplex.
  bool long_edge = rq->sides && strcmp(rq->sides, "two-sided-long-edge") == 0;
  bool short_edge = rq->sides && strcmp(rq->sides, "two-sided-short-edge") == 0;
  if (long_edge || short_edge) {
    if (!s->type->duplex_ok)
      warn(s, "two-sided printing needs plain paper; printing one-sided.");
    else if (s->size.envelope)
      warn(s, "two-sided printing is not possible on envelopes; printing one-sided.");
    else if (!s->size.duplex_ok || s->borderless)
      warn(s, "two-sided printing is not possible on %s%s; printing one-sided.",
           s->size.pwg_name, s->borderless ? " borderless" : "");
    else
      s->duplex = long_edge ? BRJ_DUPLEX_LONG : BRJ_DUPLEX_SHORT;
  }

  // 6. Thickness and media code.
  s->thickness = s->size.envelope ? 4 : s->type->thickness;
  s->hbp_media = s->type->hbp_media;

  // 7. Mode. Photo and inkjet paper have no black ink: mono is composite CMY.
  s->use_k = plain;
  s->exact = !plain || !rq->printer_colors;
  s->color = rq->color || !s->use_k;
  if (!plain && rq->slow_drying)
    warn(s, "slow-drying is for plain paper only; ignored.");
  s->slow_drying = plain && rq->slow_drying;
  s->duplex_mode = s->duplex == BRJ_DUPLEX_NONE ? 0 : rq->duplex_mode;
  s->colors = rq->color_mode != BRJ_COLORS_AUTO ? rq->color_mode
              : plain                           ? BRJ_COLORS_VIVID
                                                : BRJ_COLORS_NATURAL;
  if (!plain)
    s->grey = !rq->color;
  else if (s->exact && (s->duplex != BRJ_DUPLEX_NONE || s->slow_drying) && !s->color)
    // Brother's driver mixes two-sided greys from all four inks (§7.7).
    s->color = s->grey = true;
  bool draft = rq->quality == IPP_QUALITY_DRAFT;
  brj_hbp_set_mode(s, choose_mode(s, rq));
  if (rq->bidirectional == BRJ_BIDI_OFF && !always_both_ways(s, rq))
    s->D = 0xFF;
  else if ((rq->bidirectional == BRJ_BIDI_ON || fast_choice(s, rq)) &&
           !s->size.envelope && s->mode != BRJ_MODE_BEST)
    s->D = 0x00;
  if (!known && s->thickness) // Brother's driver allows no other
    s->D = 0xFF;
  s->direction_rule = s->direction_rule && s->D == 0x00;

  // 8. Less ink where Brother's own way is not ported.
  s->ink_scale = 1.0f;
  if (draft && !s->exact) // the printer's own colours have no Draft
    s->ink_scale *= 0.8f;
  // Brother accepts the dither switch in other modes but uses diffusion.
  s->dither = rq->dither && s->exact && !s->slow_drying &&
              s->duplex == BRJ_DUPLEX_NONE &&
              (s->mode == BRJ_MODE_NORMAL || s->mode == BRJ_MODE_DRAFT);
  if (rq->dither && !s->exact)
    warn(s, "dither needs brother-color-match=windows; ignored.");
  s->enhance = rq->enhance && s->exact;
  s->enhancement = rq->enhancement;
  s->landscape = rq->landscape;
  if (rq->enhance && !s->exact)
    warn(s, "colour enhancement needs brother-color-match=windows; ignored.");
  s->ink_save = rq->ink_save && s->exact;
  if (s->ink_save) // Brother's filter needs the whole page
    s->band_lines = s->src_height;
  if (rq->ink_save && !s->exact)
    s->ink_scale *= 0.7f;

  // 9. JPEG instead of dots: the papers and qualities Brother's driver does it
  // for. It is a choice of speed, so nothing is said about the others.
  s->jpeg = rq->speed_transfer && s->exact && s->duplex == BRJ_DUPLEX_NONE &&
            !s->size.envelope && s->type->paper != BRJ_PAPER_TRANSPARENCY &&
            s->mode != BRJ_MODE_BEST &&
            (!plain || (s->mode == BRJ_MODE_PHOTO && rq->color));
  return true;
}
