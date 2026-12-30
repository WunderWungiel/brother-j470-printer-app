// SPDX-License-Identifier: GPL-3.0-or-later
#include "filters.h"

#include "hbp_settings.h"
#include "ink_tables.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

enum { REACH = 9, BOX = 2 * REACH + 1 };

// Mean of the inverted line over BOX pixels, for all three colours. Beyond
// the ends counts as black.
static void blur_line(const uint8_t *rgb, unsigned width, uint8_t *out) {
  for (int c = 0; c < 3; c++) {
    unsigned sum = 0;
    for (int x = -REACH; x <= REACH; x++)
      sum += x < 0 || x >= (int)width ? 255 : 255 - rgb[3 * x + c];
    for (int x = 0; x < (int)width; x++) {
      out[3 * x + c] = (uint8_t)(sum / BOX);
      int gone = x - REACH, next = x + REACH + 1;
      sum -= gone < 0 ? 255 : 255 - rgb[3 * gone + c];
      sum += next >= (int)width ? 255 : 255 - rgb[3 * next + c];
    }
  }
}

// Brother's "colour dodge": how much of the pixel stands out from around it.
static uint8_t dodge(uint8_t px, uint8_t around) {
  if (px + around >= 255)
    return brj_ink_save_tone[255];
  return brj_ink_save_tone[(int)((float)(px * 255) * brj_ink_save_part[around])];
}

static void save_line(const uint8_t *rgb, const unsigned *sums, unsigned width,
                      uint8_t *out) {
  for (unsigned x = 0; x < width; x++, rgb += 3, sums += 3, out += 3) {
    int lighter = 0;
    for (int c = 0; c < 3; c++)
      lighter += dodge(rgb[c], (uint8_t)(sums[c] / BOX)) - rgb[c];
    lighter = lighter > 0 ? lighter * 338 >> 10 : 0; // a third
    for (int c = 0; c < 3; c++) {
      int v = rgb[c] + lighter;
      out[c] = v < 255 ? brj_ink_save_light[v] : 255;
    }
  }
}

// Reads a line; Brother's filter takes 0 as 1.
static void read_line(const brj_page_t *in, unsigned y, unsigned width, uint8_t *rgb) {
  brj_page_rgb(in, y, 0, width, rgb);
  for (size_t i = 0; i < 3 * (size_t)width; i++)
    rgb[i] += !rgb[i];
}

brj_page_t *brj_filter_ink_save(const brj_page_t *in, unsigned dpi,
                                unsigned width, unsigned height) {
  const size_t n = 3 * (size_t)width;
  brj_page_t *page = brj_page_new(width, height, dpi, 3);
  uint8_t *ring = malloc(BOX * n), *rgb = malloc(2 * n);
  unsigned *sums = malloc(n * sizeof *sums);
  bool ok = page && ring && rgb && sums;
  if (ok) {
    memset(ring, 0xFF, BOX * n);
    for (size_t i = 0; i < n; i++)
      sums[i] = BOX * 255;
  }
  // Line y needs the lines up to y + REACH; ring[y % BOX] holds line y blurred.
  for (unsigned next = 0; ok && next < height + REACH; next++) {
    uint8_t *slot = ring + next % BOX * n;
    for (size_t i = 0; i < n; i++)
      sums[i] -= slot[i];
    if (next < height) {
      read_line(in, next, width, rgb);
      blur_line(rgb, width, slot);
    } else
      memset(slot, 0xFF, n);
    for (size_t i = 0; i < n; i++)
      sums[i] += slot[i];
    if (next >= REACH) {
      read_line(in, next - REACH, width, rgb);
      save_line(rgb, sums, width, rgb + n);
      ok = brj_page_line(page, rgb + n);
    }
  }
  free(ring);
  free(rgb);
  free(sums);
  if (!ok) {
    brj_page_free(page);
    return NULL;
  }
  return page;
}

// ---- colour enhancement ---------------------------------------------------
// The order and width of every step are Brother's; a rounding more or less
// changes dots.

// Values from this up in all three colours count as near white.
enum { NEAR_WHITE = 0xD0, WHITE_LOW = 0xE0 };

typedef struct {
  // [0 .. 255]: how often each value occurs, all colours together. From 256
  // on: near-white pixels only, value * 3 + colour, colours in reverse.
  // Brother's search for the darkest and lightest values starts at 256 by
  // mistake, so it sees the start of the second part.
  int count[256 + 3 * 256];
  uint8_t lut[256][3];
} levels_t;

// Brother's driver means to count every pixel of a band but never moves on
// from the first one.
static void count_band(levels_t *l, const uint8_t first[3], int pixels, bool grey) {
  bool near = !grey;
  for (int c = 0; c < 3; c++) {
    l->count[first[c]] += pixels;
    near &= first[c] >= NEAR_WHITE;
  }
  for (int c = 0; near && c < 3; c++)
    l->count[256 + 3 * first[c] + 2 - c] += pixels;
}

// How far each colour is stretched so that near white becomes white.
static void white_scale(const levels_t *l, int all, const brj_enhance_t *e,
                        double scale[3]) {
  const int *near = l->count + 256;
  const int off[3] = {e->red, e->green, e->blue}, shift = e->white_balance * 10;
  int found = 0, limit = all / 300, v[3];
  const int step = (int)(100.0f / 100.0 * limit / (256.0 - WHITE_LOW));
  for (int i = 0; i < 256; i++)
    found += near[3 * i];
  if (limit > found)
    limit = found;
  for (int c = 0; c < 3; c++) {
    int sum = 0, left = limit, i = 255;
    for (; i > 0; i--) {
      left -= step;
      sum += near[3 * i + c];
      if (sum > left)
        break;
    }
    v[c] = i < WHITE_LOW ? WHITE_LOW : i;
  }
  int most = v[0] > v[1] ? v[0] : v[1], least = v[0] < v[1] ? v[0] : v[1];
  most = most > v[2] ? most : v[2];
  least = least < v[2] ? least : v[2];
  if (most == least)
    v[0] -= shift; // the first colour only: Brother's mistake or not, it is so
  else
    for (int c = 0; c < 3; c++)
      v[c] -= (int)(((float)most - (float)v[c]) * (float)shift / (float)(most - least));
  float top = (float)v[0] - (float)off[0];
  for (int c = 1; c < 3; c++)
    if ((float)(v[c] - off[c]) > top)
      top = (float)v[c] - (float)off[c];
  for (int c = 0; c < 3; c++)
    scale[c] = (double)(top / (float)(v[c] - off[c]));
}

static void make_levels(levels_t *l, const brj_enhance_t *e, bool grey) {
  int all = 0;
  uint32_t weighted = 0; // wraps on large pages, as in the original
  for (int i = 0; i < 256; i++) {
    all += l->count[i];
    weighted += (uint32_t)l->count[i] * (uint32_t)i;
  }
  const int *count = l->count + 256;
  const float n = (float)all, mid = (float)(e->brightness + 128);

  int sum = 0, left = (int)((double)(n * 2.0f) / 100.0), step = left / 24, lo = 0;
  for (; lo < 255; lo++) {
    sum += count[lo];
    left -= step;
    if (sum > left)
      break;
  }
  lo = lo > 24 ? 24 : lo;
  sum = 0, left = (int)((double)(n * 1.0f) / 100.0), step = left / (256 - 236);
  int hi = 255, white = 255;
  for (; hi > 0; hi--) {
    sum += count[hi];
    left -= step;
    if (sum > left)
      break;
  }
  hi = (hi < 236 ? 236 : hi) - e->contrast;
  hi = hi > 255 ? 255 : hi;
  hi = hi < (int)mid ? (int)mid : hi;
  lo += e->contrast;
  lo = lo < 0 ? 0 : lo;
  lo = lo > (int)mid ? (int)mid : lo;
  for (; white > 0; white--) {
    sum += count[white];
    if (sum > (int)((double)(n * 6.0f) / 100.0))
      break;
  }

  // The page's mean, pulled in.
  const double low = lo, range = hi - lo;
  float mean = (float)(((double)((float)weighted / n) - low) * 255.0 / range);
  float pulled = (mean - 120.0f) / 25.0f + 120.0f;
  pulled = pulled > (float)hi ? (float)hi : pulled;
  mean = mean > pulled ? pulled : mean;
  pulled = 112.0f - (112.0f - mean) / 25.0f;
  pulled = (float)lo > pulled ? (float)lo : pulled;
  mean = pulled > mean ? pulled : mean;

  double scale[3] = {1, 1, 1};
  if (!grey)
    white_scale(l, all, e, scale);
  double a = (float)white < 208.0f ? (double)((208.0f - (float)white) / 208.0f) : 0;
  double b = mean < mid ? (double)((mid - mean) / mid) : 0;
  const double bright = 1.0 - pow(b * a, 3.0);
  const double weight = pow(bright, (double)3.0f / 100.0);
  for (int i = 0; i < 256; i++)
    for (int c = 0; c < 3; c++) {
      const double v = grey ? (double)i : (double)i * scale[c];
      float f;
      if (!(low < v))
        f = 0;
      else if (!(v < (double)hi))
        f = 255;
      else if (mid < mean) {
        double curve = pow((v - low) / range, 3.0);
        f = (float)(curve * (255.0 - (double)((float)(hi - lo) * mid / (mean - (float)lo))) +
                    (double)mid * (v - low) / (double)(mean - (float)lo));
      } else {
        double slope = (255.0 - (double)mid) / (double)((float)hi - mean);
        double rest = (double)hi - v;
        double curve = pow(rest / range, 3.0);
        double up = 255.0 - (curve * (255.0 - range * slope) + slope * rest);
        double lift = pow((v - low) / range, (double)3.0f / 100.0);
        f = (float)(up * weight + lift * 255.0 * (1.0 - weight));
      }
      l->lut[i][c] = (uint8_t)(int64_t)f;
    }
}

// sRGB primaries, D65, and back, as Brother rounds them.
static const double to_xyz[9] = {
    0.41239, 0.35758, 0.18048,
    0.21264, 0.71517, 0.07219,
    0.01933, 0.11919, 0.95053};
static const double to_rgb[9] = {
    3.241, -1.5374, -0.4986,
    -0.9692, 1.876, 0.0416,
    0.0556, -0.204, 1.057};
static const double white_xyz[3] = {
    0.95046, 1.0, 1.08906};

static double lab_f(double t) {
  return t <= 0.008856 ? t * 7.787 + 0.13793103448275862 : pow(t, 0.3333333333333333);
}

static double lab_inverse(double t) {
  return t <= 0.2069 ? (t - 0.13793103448275862) / 7.787 : pow(t, 3.0);
}

// Makes a colour stronger or weaker: chroma in CIE Lab by `percent`, by no
// more than `most`.
static void strengthen(double v[3], double percent, double most) {
  double xyz[3], f[3];
  for (int c = 0; c < 3; c++)
    v[c] = pow(v[c] / 255.0, (double)2.2f);
  for (int i = 0; i < 3; i++) {
    xyz[i] = 0;
    for (int c = 0; c < 3; c++)
      xyz[i] = to_xyz[3 * i + c] * v[c] + xyz[i];
    f[i] = lab_f(xyz[i] / white_xyz[i]);
  }
  double a = (f[0] - f[1]) * 500.0, b = (f[1] - f[2]) * 200.0;
  const double light = f[1] * 116.0 - 16.0, pi = 3.141592654;
  double hue = atan2(b, a) * 180.0 / pi, chroma = sqrt(b * b + a * a);
  if (hue < 0)
    hue += 360.0;
  double more = percent * chroma / 100.0;
  if (more < 0 ? more < most : more > most)
    more = most;
  chroma += more;
  hue = hue * pi / 180.0;
  a = cos(hue) * chroma;
  b = sin(hue) * chroma;
  f[1] = (light + 16.0) / 116.0;
  f[2] = f[1] - b / 200.0;
  f[0] = a / 500.0 + f[1];
  for (int i = 0; i < 3; i++)
    xyz[i] = lab_inverse(f[i]) * white_xyz[i];
  for (int c = 0; c < 3; c++) {
    double s = 0;
    for (int i = 0; i < 3; i++)
      s = xyz[i] * to_rgb[3 * c + i] + s;
    s = pow(s, 1.0 / (double)2.2f) * 255.0 + 0.5;
    // Outside the printable colours s can be no number; Brother's gets 0.
    v[c] = s > 255.0 ? 255.0 : s >= 0 ? s : 0;
  }
}

static void enhance_line(const levels_t *l, const brj_enhance_t *e, uint8_t *rgb,
                         unsigned width) {
  static const double percent[5] = {-40, -20, 20, 40, 60}, most[5] = {-6, -3, 3, 6, 9};
  uint8_t last[3] = {255, 255, 255}, out[3];
  memcpy(out, l->lut[255], 3);
  for (unsigned x = 0; x < width; x++, rgb += 3) {
    if (memcmp(rgb, last, 3) != 0) {
      memcpy(last, rgb, 3);
      double v[3] = {rgb[0], rgb[1], rgb[2]};
      // Without a density setting colours keep their strength.
      bool ends = (rgb[0] & rgb[1] & rgb[2]) == 255 || !(rgb[0] | rgb[1] | rgb[2]);
      if (e->density && !ends)
        strengthen(v, percent[e->density + 2], most[e->density + 2]);
      for (int c = 0; c < 3; c++)
        out[c] = l->lut[(uint8_t)(int64_t)v[c]][c];
    }
    memcpy(rgb, out, 3);
  }
}

brj_page_t *brj_filter_enhance(const brj_page_t *in, unsigned dpi, unsigned width,
                               unsigned height, unsigned band, const brj_enhance_t *e,
                               bool grey, bool landscape) {
  brj_page_t *page = brj_page_new(width, height, dpi, 3);
  uint8_t *rgb = malloc(3 * (size_t)width);
  levels_t *l = calloc(1, sizeof *l);
  bool ok = page && rgb && l && band;
  for (unsigned y = 0; ok && y < height; y += band) {
    unsigned lines = height - y < band ? height - y : band;
    brj_page_rgb(in, landscape ? y + lines - 1 : y, 0, 1, rgb);
    count_band(l, rgb, (int)(width * lines), grey);
  }
  if (ok)
    make_levels(l, e, grey);
  for (unsigned y = 0; ok && y < height; y++) {
    brj_page_rgb(in, y, 0, width, rgb);
    enhance_line(l, e, rgb, width);
    ok = brj_page_line(page, rgb);
  }
  free(rgb);
  free(l);
  if (!ok) {
    brj_page_free(page);
    return NULL;
  }
  return page;
}

// ---- both ------------------------------------------------------------------

bool brj_filter_page(const brj_hbp_settings_t *s, const brj_page_t *in,
                     brj_page_t **out) {
  const unsigned dpi = s->src_dpi, w = s->src_width, h = s->src_height;
  brj_page_t *enhanced = NULL;
  *out = NULL;
  if (s->enhance) {
    enhanced = *out = brj_filter_enhance(in, dpi, w, h, s->band_lines, &s->enhancement,
                                         !s->color || s->grey,
                                         s->landscape || brj_page_landscape(in));
    if (!enhanced)
      return false;
    in = enhanced;
  }
  if (s->ink_save) {
    *out = brj_filter_ink_save(in, dpi, w, h);
    brj_page_free(enhanced);
  }
  return *out || !(s->enhance || s->ink_save);
}
