// SPDX-License-Identifier: GPL-3.0-or-later
// Colour pipeline: a naive composite sRGB -> CMYK for HQ output, and the
// measured conversion for plain colour (docs/protocol/hbp.md §7.6). Plain mode
// matches the printer's own rendering: ink fractions fitted to scans of both
// on stationery (tools/rig/print/fit_scan.py), stored in color_calibration.h. The table is interpolated in HSV; the neutral axis
// uses its own 11-step table so greys do not pick up a colour cast. Media
// ink limits, then quality/ink-save scaling, are still applied after
// conversion. Mono is unchanged.
//
// Geometry is worked out in page units of 1/1200 in across and 1/2400 in
// down, which every input and device resolution divides:
//   device pixel i -> page x = 2*left + i*(1200/x_dpi)
//   device row j   -> page y = 4*top  + j*(2400/y_dpi)
// and the input pixel under page (x, y) is (x*in_dpi/1200, y*in_dpi/2400).
// When the input is finer than the device rows (600 in, plain 300 down) a
// device row averages the n = in_dpi/y_dpi input lines it covers.
#include "color.h"

#include "color_calibration.h"

#include <stdlib.h>
#include <string.h>

struct brj_color_s {
  brj_hbp_settings_t s;
  unsigned in_w, in_h, in_dpi, ch, np;
  unsigned dev_rows; // device rows in the imageable area
  unsigned n;        // input lines per device row (1 when replicating)
  unsigned j;        // next device row
  unsigned line;     // next input line
  bool pending;      // acc holds part of row j
  int left, top;     // printable area's corner on the input, 1/600 in
  int32_t *xmap;     // device pixel -> input pixel, -1 = outside the input
  uint8_t *conv;     // np planes of in_w ink values for the current line
  uint16_t *acc;     // np planes of width_px sums (n > 1 only)
  uint8_t *out;      // np planes of width_px
};

static uint8_t ink(const brj_hbp_settings_t *s, float v) {
  float f = v * s->ink_scale + 0.5f;
  return f >= 255.0f ? 255 : f <= 0.0f ? 0 : (uint8_t)f;
}

// Media ink limits (hbp.md §7.6): each plane scaled to its maximum, then all
// planes scaled down together if their sum passes the media's total cap.
// Settings built without a media type are left unlimited.
static void limit(const brj_hbp_settings_t *s, float v[4]) {
  if (!s->type)
    return;
  float sum = 0.0f;
  for (int i = 0; i < 4; i++) {
    v[i] *= s->type->ink_max[i];
    sum += v[i];
  }
  float cap = s->type->ink_total * 255.0f;
  if (sum > cap)
    for (int i = 0; i < 4; i++)
      v[i] *= cap / sum;
}

// Knots of the measured table (gen-color-table.py). Hue knots are 60 degrees
// apart; the table stores them from red, in order.
static const float cal_sat[6] = {0.05f, 0.1f, 0.25f, 0.5f, 0.75f, 1.0f};
static const float cal_val[5] = {0.1f, 0.2f, 0.3f, 0.6f, 1.0f};

static void bracket(const float *knots, int n, float x, int *i, float *t) {
  if (x <= knots[0]) {
    *i = 0;
    *t = 0.0f;
  } else if (x >= knots[n - 1]) {
    *i = n - 1;
    *t = 0.0f;
  } else {
    int j = 0;
    while (j < n - 2 && x >= knots[j + 1])
      j++;
    *i = j;
    *t = (x - knots[j]) / (knots[j + 1] - knots[j]);
  }
}

// sRGB (8-bit) -> normalised C,M,Y,K ink fractions for plain colour.
// The chromatic grid is interpolated in HSV; below the first saturation knot
// it blends smoothly into the neutral table, so light tints stay near grey.
static void calibrated(const uint8_t r, const uint8_t g, const uint8_t b,
                       float out[4]) {
  int mx = r > g ? (r > b ? r : b) : (g > b ? g : b);
  int mn = r < g ? (r < b ? r : b) : (g < b ? g : b);
  float val = mx / 255.0f;
  float chroma = (mx - mn) / 255.0f;
  float sat = val > 0.0f ? chroma / val : 0.0f;
  float hue = 0.0f;
  if (chroma > 0.0f) {
    float d = (float)(mx - mn);
    if (mx == r) {
      hue = 60.0f * (float)(g - b) / d;
      if (hue < 0.0f)
        hue += 360.0f;
    } else if (mx == g) {
      hue = 60.0f * ((float)(b - r) / d + 2.0f);
    } else {
      hue = 60.0f * ((float)(r - g) / d + 4.0f);
    }
  }

  int hi = (int)(hue / 60.0f);
  if (hi > 5)
    hi = 5;
  float ht = hue / 60.0f - hi;
  int h1 = (hi + 1) % 6;
  int si, vi;
  float st, vt;
  bracket(cal_sat, 6, sat, &si, &st);
  bracket(cal_val, 5, val, &vi, &vt);
  int sj = st == 0.0f ? si : si + 1;
  int vj = vt == 0.0f ? vi : vi + 1;

  float c[4] = {0.0f, 0.0f, 0.0f, 0.0f};
  for (int h = 0; h < 2; h++) {
    int hn = h ? h1 : hi;
    float hw = h ? ht : 1.0f - ht;
    for (int s = 0; s < 2; s++) {
      int sn = s ? sj : si;
      float sw = s ? st : 1.0f - st;
      for (int v = 0; v < 2; v++) {
        int vn = v ? vj : vi;
        float vw = v ? vt : 1.0f - vt;
        float w = hw * sw * vw;
        for (int p = 0; p < 4; p++)
          c[p] += w * brj_color_chroma[hn][sn][vn][p];
      }
    }
  }

  // All hues converge to the same black at value zero.
  if (val < cal_val[0]) {
    float t = val / cal_val[0];
    for (int p = 0; p < 4; p++)
      c[p] = brj_color_neutral[0][p] * (1.0f - t) + c[p] * t;
  }

  if (sat >= cal_sat[0]) {
    memcpy(out, c, sizeof c);
    return;
  }
  float x = val * 10.0f;
  int ni = (int)x;
  if (ni > 9)
    ni = 9;
  float nt = x - ni;
  float w = sat / cal_sat[0];
  for (int p = 0; p < 4; p++) {
    float n = brj_color_neutral[ni][p] * (1.0f - nt) +
              brj_color_neutral[ni + 1][p] * nt;
    out[p] = n * (1.0f - w) + c[p] * w;
  }
}

void brj_color_rgb_to_cmyk(const brj_hbp_settings_t *s, uint8_t r, uint8_t g,
                           uint8_t b, uint8_t out[4]) {
  if (!s->color) {
    int k = 255 - ((int)r * 77 + (int)g * 150 + (int)b * 29) / 256;
    float v[4] = {0.0f, 0.0f, 0.0f, (float)k};
    limit(s, v);
    out[0] = out[1] = out[2] = 0;
    out[3] = ink(s, v[3]);
    return;
  }
  float v[4];
  if (s->use_k) {
    calibrated(r, g, b, v);
    for (int i = 0; i < 4; i++)
      v[i] *= 255.0f;
  } else {
    // HQ stays on the uncalibrated composite path; its pass layout is separate.
    v[0] = (float)(255 - r);
    v[1] = (float)(255 - g);
    v[2] = (float)(255 - b);
    v[3] = 0.0f;
  }
  limit(s, v);
  for (int i = 0; i < 4; i++)
    out[i] = ink(s, v[i]);
}

void brj_color_free(brj_color_t *c) {
  if (!c)
    return;
  free(c->xmap);
  free(c->conv);
  free(c->acc);
  free(c->out);
  free(c);
}

brj_color_t *brj_color_new(const brj_hbp_settings_t *s, unsigned in_width,
                           unsigned in_height, unsigned in_dpi,
                           unsigned in_channels) {
  if (!s || !s->layout || in_width == 0 || in_height == 0 || in_dpi == 0 ||
      (in_channels != 1 && in_channels != 3) || 1200 % in_dpi != 0 ||
      in_dpi > s->x_dpi || 1200 % s->x_dpi != 0 || 2400 % s->y_dpi != 0 ||
      (s->y_dpi % in_dpi != 0 && in_dpi % s->y_dpi != 0))
    return NULL;
  brj_color_t *c = calloc(1, sizeof *c);
  if (!c)
    return NULL;
  c->s = *s;
  c->in_w = in_width, c->in_h = in_height, c->in_dpi = in_dpi;
  c->ch = in_channels;
  c->np = s->color ? 4 : 1;
  c->dev_rows = (unsigned)((unsigned long)s->layout->height_px * s->y_dpi / 600);
  brj_hbp_area_origin(s->layout, in_width * (600 / in_dpi), in_height * (600 / in_dpi),
                      600, &c->left, &c->top);
  c->n = in_dpi > s->y_dpi ? in_dpi / s->y_dpi : 1;

  size_t w = s->width_px;
  c->xmap = malloc(w * sizeof *c->xmap);
  c->conv = malloc((size_t)c->np * in_width);
  c->out = malloc((size_t)c->np * w);
  if (c->n > 1)
    c->acc = calloc((size_t)c->np * w, sizeof *c->acc);
  if (!c->xmap || !c->conv || !c->out || (c->n > 1 && !c->acc)) {
    brj_color_free(c);
    return NULL;
  }
  long xstep = 1200 / s->x_dpi;
  for (size_t i = 0; i < w; i++) {
    long at = 2l * c->left + (long)i * xstep;
    long src = at * (long)in_dpi / 1200;
    c->xmap[i] = at >= 0 && src < (long)in_width ? (int32_t)src : -1;
  }
  return c;
}

// First input line under device row j; negative above the page.
static long row_line(const brj_color_t *c, unsigned j) {
  long y = 4l * c->top + (long)j * (2400 / (long)c->s.y_dpi);
  long d = 2400 / (long)c->in_dpi;
  return y >= 0 ? y / d : -((-y + d - 1) / d);
}

// Converts one input line into c->conv, planar, ink 0..255.
static void convert(brj_color_t *c, const uint8_t *line) {
  uint8_t px[4];
  unsigned w = c->in_w, k0 = c->np == 1 ? 3 : 0;
  for (unsigned x = 0; x < w; x++) {
    if (c->ch == 1)
      brj_color_rgb_to_cmyk(&c->s, line[x], line[x], line[x], px);
    else
      brj_color_rgb_to_cmyk(&c->s, line[3 * x], line[3 * x + 1], line[3 * x + 2], px);
    for (unsigned p = 0; p < c->np; p++)
      c->conv[(size_t)p * w + x] = px[k0 + p];
  }
}

static bool emit_out(brj_color_t *c, brj_color_emit_fn emit, void *ctx) {
  const uint8_t *planes[4] = {0};
  for (unsigned p = 0; p < c->np; p++)
    planes[p] = c->out + (size_t)p * c->s.width_px;
  c->j++;
  return emit(ctx, planes);
}

static bool emit_average(brj_color_t *c, brj_color_emit_fn emit, void *ctx) {
  size_t total = (size_t)c->np * c->s.width_px;
  for (size_t i = 0; i < total; i++)
    c->out[i] = (uint8_t)((c->acc[i] + c->n / 2) / c->n);
  memset(c->acc, 0, total * sizeof *c->acc);
  c->pending = false;
  return emit_out(c, emit, ctx);
}

bool brj_color_line(brj_color_t *c, const uint8_t *line, brj_color_emit_fn emit,
                    void *ctx) {
  long L = c->line++;
  while (c->j < c->dev_rows && row_line(c, c->j) + (long)c->n <= 0) {
    memset(c->out, 0, (size_t)c->np * c->s.width_px); // above the page
    if (!emit_out(c, emit, ctx))
      return false;
  }
  if (c->j >= c->dev_rows || L < row_line(c, c->j))
    return true; // below the imageable area, or above its next row
  convert(c, line);
  size_t w = c->s.width_px;

  if (c->n > 1) {
    for (unsigned p = 0; p < c->np; p++) {
      const uint8_t *src = c->conv + (size_t)p * c->in_w;
      uint16_t *dst = c->acc + (size_t)p * w;
      for (size_t i = 0; i < w; i++)
        if (c->xmap[i] >= 0)
          dst[i] += src[c->xmap[i]];
    }
    c->pending = L < row_line(c, c->j) + (long)c->n - 1;
    return c->pending || emit_average(c, emit, ctx);
  }

  for (unsigned p = 0; p < c->np; p++) {
    const uint8_t *src = c->conv + (size_t)p * c->in_w;
    uint8_t *dst = c->out + (size_t)p * w;
    for (size_t i = 0; i < w; i++)
      dst[i] = c->xmap[i] >= 0 ? src[c->xmap[i]] : 0;
  }
  while (c->j < c->dev_rows && row_line(c, c->j) == L)
    if (!emit_out(c, emit, ctx))
      return false;
  return true;
}

bool brj_color_flush(brj_color_t *c, brj_color_emit_fn emit, void *ctx) {
  return !c->pending || c->j >= c->dev_rows || emit_average(c, emit, ctx);
}
