// SPDX-License-Identifier: GPL-3.0-or-later
// Tests: tests/test_plain.c, and dot for dot against Brother's captures in
// tests/tools/test_plain_exact.py. docs/protocol/hbp.md §7.7 tells how it was
// compared with the Windows driver's own code.
//
// Integer widths, truncations and evaluation order follow Brother's code:
// changing any of them changes dots.
#include "plain.h"

#include "plain_tables.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>

enum { INK_MAX = 1023, SEED_PAD = 64 };

// What Brother's driver changes with the paper size and two-sided printing.
// Planes are K, C, M, Y.
typedef struct {
  const uint16_t (*grid)[4]; // unused when only black prints
  int curves;                // index into curve_cmy and curve_k
  int limit;                 // most ink in all, 0..4092
  // Ink taken off the running value by dot sizes 1..4. Before noise, a size's
  // threshold is the level of the size below it.
  int16_t levels[4][4];
  int16_t blank[4];          // taken off where a pixel has no ink
  int noise_shift;
} variant_t;

#define CMY_LEVELS {166, 235, 489, INK_MAX}
#define DUPLEX_CMY_LEVELS {182, 227, 466, 1536}

static const variant_t normal = {
    brj_plain_grid, 0, 1148,
    {{195, 209, 465, INK_MAX}, CMY_LEVELS, CMY_LEVELS, CMY_LEVELS},
    {211, 211, 211, 211}, 3};
static const variant_t envelope = {
    brj_plain_grid, 0, 1148,
    {CMY_LEVELS, CMY_LEVELS, CMY_LEVELS, CMY_LEVELS},
    {211, 211, 211, 211}, 3};
#define DUPLEX(grid)                                                       \
  {grid, 1, 868,                                                           \
   {{173, 226, 448, 1536}, DUPLEX_CMY_LEVELS, DUPLEX_CMY_LEVELS,           \
    DUPLEX_CMY_LEVELS},                                                    \
   {103, 109, 109, 109}, 2}
static const variant_t duplex = DUPLEX(brj_plain_grid_duplex);
static const variant_t duplex_grey = DUPLEX(brj_plain_grid_duplex_grey);

static const variant_t *variant_for(const brj_hbp_settings_t *s) {
  if (s->duplex != BRJ_DUPLEX_NONE)
    return s->grey ? &duplex_grey : &duplex;
  return s->size && s->size->envelope ? &envelope : &normal;
}

// Ink curves (one-sided, two-sided) resampled to 1024 steps, and grey -> K.
// Built once.
static uint16_t curve_cmy[2][1024], curve_k[2][1024];
static int16_t curve_mono[256];
static uint16_t weights[4913][9]; // sum, then one per corner; [b][g][r]
static pthread_once_t tables_once = PTHREAD_ONCE_INIT;

static uint16_t resample(const uint16_t *t, int i) {
  float f = ((float)i / 1023.0f) * 255.0f;
  unsigned u = (unsigned)f;
  f -= (float)u;
  if (f == 0.0f || u + 1 > 255)
    return (uint16_t)(((float)t[u] * 1023.0f) / 65535.0f);
  float a = t[u], b = t[u + 1];
  return (uint16_t)((((1.0f - f) * a + b * f) * 1023.0f) / 65535.0f);
}

// Corner k of a lattice cell: bit 2 = next r, bit 1 = next b, bit 0 = next g.
static void build_tables(void) {
  for (int i = 0; i < 1024; i++) {
    curve_cmy[0][i] = resample(brj_plain_curve_cmy, i);
    curve_k[0][i] = resample(brj_plain_curve_k, i);
    curve_cmy[1][i] = resample(brj_plain_curve_duplex_cmy, i);
    curve_k[1][i] = resample(brj_plain_curve_duplex_k, i);
  }
  for (int i = 0; i < 256; i++)
    curve_mono[i] =
        (int16_t)(((float)brj_plain_curve_mono[i] * 1023.0f) / 65535.0f);
  for (int i = 0; i < 4913; i++) {
    // Tetrahedral interpolation: walk from corner 0 to 7 along the largest
    // remaining fraction.
    int v[3] = {i % 17, i / 17 % 17, i / 289}, bit[3] = {4, 1, 2};
    for (int pass = 0; pass < 2; pass++)
      for (int j = 0; j < 2; j++)
        if (v[j] < v[j + 1]) {
          int t = v[j];
          v[j] = v[j + 1], v[j + 1] = t;
          t = bit[j];
          bit[j] = bit[j + 1], bit[j + 1] = t;
        }
    int hi = 16, corner = 0;
    for (int j = 0; j < 4; j++) {
      int lo = j < 3 ? v[j] : 0;
      weights[i][1 + corner] += (uint16_t)((hi - lo) * 8192 / 3);
      hi = lo;
      if (j < 3)
        corner |= bit[j];
    }
    for (int k = 0; k < 8; k++) {
      weights[i][1 + k] -= brj_plain_weight_fix[i] >> k & 1;
      weights[i][0] += weights[i][1 + k];
    }
  }
}

// Colour pages count 254 as white; greys made of four inks do not.
static int white(int v) { return v == 254 ? 255 : v; }

static int luminance(int r, int g, int b) {
  return (59 * g + 11 * b + 30 * r) / 100;
}

static void rgb_to_cmyk(const variant_t *va, int r, int g, int b,
                        int16_t out[4]) {
  static const int corner[8] = {0, 17, 1, 18, 289, 306, 290, 307};
  int t[4];
  if (r + g + b == 0 || r + g + b == 765) {
    const uint16_t *e = va->grid[r ? 4912 : 0];
    for (int i = 0; i < 4; i++)
      t[i] = e[i];
  } else {
    int fr = (r & 15) + (r == 255), fg = (g & 15) + (g == 255),
        fb = (b & 15) + (b == 255);
    const uint16_t *w = weights[(fb * 17 + fg) * 17 + fr];
    int cell = ((r >> 4) * 17 + (g >> 4)) * 17 + (b >> 4);
    for (int i = 0; i < 4; i++) {
      uint32_t a = 0;
      for (int k = 0; k < 8; k++)
        if (w[1 + k])
          a += (uint32_t)va->grid[cell + corner[k]][i] * w[1 + k];
      t[i] = (int)(a / w[0]);
    }
  }
  int v[4];
  for (int i = 0; i < 4; i++) {
    int x = t[i] > INK_MAX ? INK_MAX : t[i];
    v[i] = i < 3 ? curve_cmy[va->curves][x] : curve_k[va->curves][x];
  }
  int sum = v[0] + v[1] + v[2] + v[3];
  if (sum > va->limit) {
    // K never reaches the limit on its own, so C, M and Y absorb it all.
    int f = (va->limit - v[3]) * 256 / (sum - v[3]);
    for (int i = 0; i < 3; i++)
      v[i] = v[i] * f >> 8;
  }
  for (int i = 0; i < 4; i++)
    out[i] = (int16_t)v[i];
}

void brj_plain_rgb_to_cmyk(uint8_t r, uint8_t g, uint8_t b, int16_t out[4]) {
  pthread_once(&tables_once, build_tables);
  rgb_to_cmyk(&normal, white(r), white(g), white(b), out);
}

// ---- page -----------------------------------------------------------------

typedef struct {
  unsigned x0, n; // first stored input pixel, count
  uint8_t *px;
} span_t;

struct brj_plain_s {
  brj_hbp_settings_t s;
  const variant_t *va;
  unsigned in_w, in_h, in_dpi, ch, line;
  bool rotate, has_head;
  unsigned w, h, ink_w; // imageable area at 600 x 600 dpi
  span_t *rows;         // in_h
  int16_t levels[BRJ_NOZZLES][4][4];
  int droplet[4];       // K, C, M, Y, thousandths
};

void brj_plain_free(brj_plain_t *p) {
  if (!p)
    return;
  if (p->rows)
    for (unsigned i = 0; i < p->in_h; i++)
      free(p->rows[i].px);
  free(p->rows);
  free(p);
}

brj_plain_t *brj_plain_new(const brj_hbp_settings_t *s, unsigned in_width,
                           unsigned in_height, unsigned in_dpi,
                           unsigned in_channels, const brj_head_t *head,
                           bool rotate) {
  if (!s || !s->layout || s->mode != BRJ_HBP_PLAIN || !in_width || !in_height ||
      (in_dpi != 300 && in_dpi != 600) ||
      (in_channels != 1 && in_channels != 3))
    return NULL;
  pthread_once(&tables_once, build_tables);
  brj_plain_t *p = calloc(1, sizeof *p);
  if (!p)
    return NULL;
  p->s = *s;
  p->va = variant_for(s);
  p->in_w = in_width, p->in_h = in_height, p->in_dpi = in_dpi;
  p->ch = in_channels;
  p->rotate = rotate;
  p->w = s->layout->width_px;
  p->h = s->layout->height_px & ~1u;
  // Past the inked width (envelopes) the page stays blank.
  p->ink_w = s->layout->ink_width_px ? s->layout->ink_width_px : p->w;
  p->rows = calloc(in_height, sizeof *p->rows);
  if (!p->rows) {
    brj_plain_free(p);
    return NULL;
  }
  if (head) {
    p->has_head = true;
    brj_head_plain_levels(head, p->va->levels, p->levels);
    // No droplet factor may push a full ink curve past full scale.
    bool two = p->va->curves == 1;
    unsigned top_k = (two ? brj_plain_curve_duplex_k : brj_plain_curve_k)[255],
             top_c = (two ? brj_plain_curve_duplex_cmy : brj_plain_curve_cmy)[255];
    for (int c = 0; c < 4; c++) {
      int cap = (int)(65535000u / (c ? top_c : top_k));
      p->droplet[c] = head->droplet[c] < cap ? head->droplet[c] : cap;
    }
  }
  return p;
}

bool brj_plain_line(brj_plain_t *p, const uint8_t *line) {
  if (p->line >= p->in_h)
    return true;
  span_t *s = &p->rows[p->line++];
  size_t a = 0, b = (size_t)p->in_w * p->ch;
  while (a < b && line[a] == 0xFF)
    a++;
  while (b > a && line[b - 1] == 0xFF)
    b--;
  if (a == b)
    return true;
  s->x0 = (unsigned)(a / p->ch);
  s->n = (unsigned)((b + p->ch - 1) / p->ch) - s->x0;
  s->px = malloc((size_t)s->n * p->ch);
  if (!s->px)
    return false;
  memcpy(s->px, line + (size_t)s->x0 * p->ch, (size_t)s->n * p->ch);
  return true;
}

// The input pixel under imageable pixel (x, y), or NULL for white. A turned
// page is read from its last line up, but still left to right: like Brother,
// finish() mirrors the finished rows.
static const span_t *span_at(const brj_plain_t *p, unsigned y) {
  if (p->rotate)
    y = p->h - 1 - y;
  unsigned long l =
      (unsigned long)(p->s.layout->top_px + y) * p->in_dpi / 600;
  return l < p->in_h && p->rows[l].px ? &p->rows[l] : NULL;
}

static const uint8_t *pixel(const brj_plain_t *p, const span_t *s, unsigned x) {
  if (!s || x >= p->ink_w)
    return NULL;
  unsigned i = (p->s.layout->left_px + x) * p->in_dpi / 600;
  return i >= s->x0 && i - s->x0 < s->n ? s->px + (size_t)(i - s->x0) * p->ch
                                        : NULL;
}

static bool is_white(const brj_plain_t *p, const uint8_t *px) {
  return !px || (p->ch == 1 ? px[0] == 255 : (px[0] & px[1] & px[2]) == 255);
}

// Ink of the imageable pixels [l, r) of line y, 4 values each: C, M, Y, K.
static void ink_line(const brj_plain_t *p, unsigned y, unsigned l, unsigned r,
                     int16_t *out) {
  static const uint8_t blank[3] = {255, 255, 255};
  const span_t *s = span_at(p, y);
  uint32_t last = UINT32_MAX;
  int16_t ink[4] = {0};
  for (unsigned x = l; x < r; x++) {
    const uint8_t *px = pixel(p, s, x);
    if (!px)
      px = blank;
    int cr = px[0], cg = p->ch == 3 ? px[1] : cr, cb = p->ch == 3 ? px[2] : cr;
    uint32_t key = (uint32_t)(cr << 16 | cg << 8 | cb);
    if (key != last) {
      last = key;
      int lum = luminance(cr, cg, cb);
      if (!p->s.color)
        ink[3] = curve_mono[255 - lum];
      else if (p->s.grey)
        rgb_to_cmyk(p->va, lum, lum, lum, ink);
      else
        rgb_to_cmyk(p->va, white(cr), white(cg), white(cb), ink);
    }
    memcpy(out + 4 * (size_t)x, ink, sizeof ink);
  }
}

// Brother swaps in values below this for a noise-based floor.
static int floor_for(int val) {
  return val < 4 ? -320 - 64 * val : -(512 + (val - 1) / 2);
}

// Plane c's threshold noise: the same 256 x 256 field, mirrored per plane.
static int noise(int c, unsigned y, unsigned x) {
  y &= 255, x &= 255;
  if (c & 1) // C and Y
    x = 255 - x;
  if (c & 2) // M and Y
    y = 255 - y;
  return brj_plain_noise[y * 256 + x];
}

typedef struct {
  int16_t *err[4]; // 3 interleaved error rows per plane, K, C, M, Y
  unsigned phase, row, drift;
} diffusion_t;

// One device row of plane c over [l, r). Returns true if any dot was placed.
static bool diffuse(diffusion_t *d, const variant_t *va, int c, const int16_t *ink,
                    int out_plane, const int16_t sub[4], unsigned l, unsigned r,
                    uint8_t *out) {
  static const int above1[3] = {1, -2, 1}, above2[3] = {2, -1, -1};
  static const int start[3] = {6, 8, 7};
  const int pb = above1[d->phase], pa = above2[d->phase];
  const bool back = d->row & 1;
  const int dir = back ? -1 : 1, s3 = 3 * dir;
  const int16_t *lv = va->levels[c];
  const int th[4] = {0, lv[0], lv[1], lv[2]};
  bool any = false;
  for (unsigned n = 0; n < r - l; n++) {
    unsigned x = back ? r - 1 - n : l + n;
    int16_t *e = d->err[c] + start[d->phase] + 3 * (size_t)x;
    int val = ink[4 * (size_t)x + (unsigned)out_plane];
    int sum = (int16_t)((e[pb] + e[-s3]) * 2 + e[pa] + e[3 + pb] + e[-3 + pb] +
                        e[-2 * s3]);
    int t = (int16_t)((sum >> 3) + val);
    if (t < floor_for(val))
      t = (int16_t)(brj_plain_noise[d->drift] / 8 + floor_for(val));

    int nz = noise(c, d->row, 255 - x);
    if (noise(c, d->row, x) < 0x50)
      nz = (nz >> 5) + 2;
    else {
      nz = (nz >> va->noise_shift) + 0x82;
      if (nz < 2)
        nz = 2;
    }
    nz = 4 * (nz > 255 ? 255 : nz);

    if (val == 0) {
      if (++t >= nz)
        t -= va->blank[c];
    } else {
      int q = 4;
      while (q > 0 && t < th[q - 1] + nz)
        q--;
      if (q) {
        t -= sub[q - 1];
        out[x / 2] |= (uint8_t)(x & 1 ? q : q << 4);
        any = true;
      }
      if (t > val)
        t = val;
    }
    *e = (int16_t)t;
  }
  return any;
}

// Mirrors a row of n bytes, two pixels each.
static void mirror(uint8_t *row, size_t n) {
  for (size_t i = 0; i < (n + 1) / 2; i++) {
    uint8_t a = row[i], b = row[n - 1 - i];
    row[i] = (uint8_t)(b >> 4 | b << 4);
    row[n - 1 - i] = (uint8_t)(a >> 4 | a << 4);
  }
}

// Extent of the page's ink across, [*l, *r).
static bool ink_extent(const brj_plain_t *p, unsigned *l, unsigned *r) {
  *l = p->w, *r = 0;
  for (unsigned y = 0; y < p->h; y++) {
    const span_t *s = span_at(p, y);
    if (!s)
      continue;
    for (unsigned x = 0; x < *l; x++)
      if (!is_white(p, pixel(p, s, x)))
        *l = x;
    for (unsigned x = p->w; x > *r; x--)
      if (!is_white(p, pixel(p, s, x - 1)))
        *r = x;
  }
  return *r > *l;
}

bool brj_plain_finish(brj_plain_t *p, brj_plain_emit_fn emit,
                      brj_plain_nozzle_fn nozzle, void *ctx) {
  const uint8_t *none[4] = {0};
  unsigned l, r, dev_rows = p->h / 2;
  if (!ink_extent(p, &l, &r)) {
    for (unsigned i = 0; i < dev_rows; i++)
      if (!emit(ctx, none))
        return false;
    return true;
  }

  const size_t w = p->w, rb = w / 2, elen = 3 * w + SEED_PAD;
  int16_t *mem = calloc(12 * w + 4 * elen, sizeof *mem);
  uint8_t *out = malloc(4 * rb);
  if (!mem || !out) {
    free(mem);
    free(out);
    return false;
  }
  bool ok = true;
  int16_t *prev = mem, *even = mem + 4 * w, *ink = mem + 8 * w;
  diffusion_t d = {0};
  for (int c = 0; c < 4; c++)
    d.err[c] = mem + 12 * w + (size_t)c * elen;
  for (size_t i = 0; i < 3 * w + 12; i++)
    d.err[1][i] = brj_plain_seed[i & 255];
  const float scale = p->s.ink_scale;
  for (unsigned y = 0; ok && y < dev_rows; y++) {
    if (!(y & 1)) // Brother also adds a table entry here, but it is never filled
      d.drift = (d.drift + 0xFF) & 1023;
    // Each device row mixes its two page lines with the line above them.
    ink_line(p, 2 * y, l, r, even);
    memcpy(ink + 4 * l, prev + 4 * l, 4 * (size_t)(r - l) * sizeof *ink);
    ink_line(p, 2 * y + 1, l, r, prev);
    for (size_t i = 4 * (size_t)l; i < 4 * (size_t)r; i++) {
      int v = (ink[i] + 2 * even[i] + prev[i]) / 4;
      if (p->has_head) {
        v = v * p->droplet[(i + 1) & 3] / 1000;
        v = v > INK_MAX ? INK_MAX : v;
      }
      if (scale < 1.0f) // draft and ink-save: ours, not Brother's
        v = (int)((float)v * scale);
      ink[i] = (int16_t)v;
    }

    const int16_t(*sub)[4] = p->va->levels;
    if (p->has_head && nozzle)
      sub = (const int16_t(*)[4])p->levels[nozzle(ctx) % BRJ_NOZZLES];
    memset(out, 0, 4 * rb);
    const uint8_t *planes[4] = {0};
    for (int c = p->s.color ? 3 : 0; c >= 0; c--) { // table order K, C, M, Y
      int plane = (c + 3) & 3;                       // stream order C, M, Y, K
      uint8_t *o = out + (size_t)plane * rb;
      if (!diffuse(&d, p->va, c, ink, plane, sub[c], l, r, o))
        continue;
      if (p->rotate)
        mirror(o, rb);
      planes[p->s.color ? plane : 0] = o;
    }
    d.phase = (d.phase + 1) % 3;
    d.row++;
    ok = emit(ctx, planes);
  }
  free(mem);
  free(out);
  return ok;
}
