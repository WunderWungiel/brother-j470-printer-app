// SPDX-License-Identifier: GPL-3.0-or-later
// Tests: tests/test_plain.c, and byte for byte against captures of the
// Windows driver in tests/tools/test_windows_exact.py.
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

struct brj_plain_s {
  brj_hbp_settings_t s;
  const variant_t *va;
  bool has_head;
  int16_t levels[BRJ_NOZZLES][4][4];
  int droplet[4];            // K, C, M, Y, thousandths
  unsigned noise_row, drift; // carried from page to page
};

void brj_plain_free(brj_plain_t *p) { free(p); }

brj_plain_t *brj_plain_new(const brj_hbp_settings_t *s, const brj_head_t *head) {
  if (!s || !s->layout || s->mode != BRJ_MODE_NORMAL || !s->band_lines)
    return NULL;
  pthread_once(&tables_once, build_tables);
  brj_plain_t *p = calloc(1, sizeof *p);
  if (!p)
    return NULL;
  p->s = *s;
  p->va = variant_for(s);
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

// Ink of pixels [l, r) of line y, 4 values each: C, M, Y, K. rgb is scratch.
static void ink_line(const brj_plain_t *p, const brj_page_t *page, unsigned y,
                     unsigned l, unsigned r, uint8_t *rgb, int16_t *out) {
  uint32_t last = UINT32_MAX;
  int16_t ink[4] = {0};
  brj_page_rgb(page, y, l, r, rgb);
  for (unsigned x = l; x < r; x++, rgb += 3) {
    uint32_t key = (uint32_t)(rgb[0] << 16 | rgb[1] << 8 | rgb[2]);
    if (key != last) {
      last = key;
      int lum = luminance(rgb[0], rgb[1], rgb[2]);
      if (!p->s.color)
        ink[3] = curve_mono[255 - lum];
      else if (p->s.grey)
        rgb_to_cmyk(p->va, lum, lum, lum, ink);
      else
        rgb_to_cmyk(p->va, white(rgb[0]), white(rgb[1]), white(rgb[2]), ink);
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
  unsigned phase, noise_row, drift;
  bool back;       // from right to left
} diffusion_t;

// One device row of plane c over [l, r). Returns true if any dot was placed.
static bool diffuse(diffusion_t *d, const variant_t *va, int c, const int16_t *ink,
                    int out_plane, const int16_t sub[4], unsigned l, unsigned r,
                    uint8_t *out) {
  static const int above1[3] = {1, -2, 1}, above2[3] = {2, -1, -1};
  static const int start[3] = {6, 8, 7};
  const int pb = above1[d->phase], pa = above2[d->phase];
  const bool back = d->back;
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

    int nz = noise(c, d->noise_row, 255 - x);
    if (noise(c, d->noise_row, x) < 0x50)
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

typedef struct {
  const brj_page_t *page;
  bool turned;
  const brj_kernel_out_t *out;
  diffusion_t d;
  uint8_t *rgb, *dots;
  // 4 per pixel: the page line above, the upper line, the row's ink, and that
  // corrected for the head's droplets.
  int16_t *prev, *even, *ink, *put;
} work_t;

// One data row from two page lines.
static bool plain_row(brj_plain_t *p, work_t *w, unsigned y, unsigned l,
                      unsigned r) {
  const size_t rb = p->s.row_bytes;
  if (!w->d.back) // Brother also adds a table entry here, but it is never filled
    p->drift = (p->drift + 0xFF) & 1023;
  w->d.drift = p->drift;
  w->d.noise_row = p->noise_row;
  // Each data row mixes its two page lines with the line above them.
  ink_line(p, w->page, y, l, r, w->rgb, w->even);
  memcpy(w->ink + 4 * l, w->prev + 4 * l, 4 * (size_t)(r - l) * sizeof *w->ink);
  ink_line(p, w->page, w->turned ? y - 1 : y + 1, l, r, w->rgb, w->prev);
  const float scale = p->s.ink_scale;
  for (size_t i = 4 * (size_t)l; i < 4 * (size_t)r; i++) {
    int v = (w->ink[i] + 2 * w->even[i] + w->prev[i]) / 4;
    if (scale < 1.0f) // draft and ink-save: ours, not Brother's
      v = (int)((float)v * scale);
    w->ink[i] = (int16_t)v;
    if (p->has_head) {
      v = v * p->droplet[(i + 1) & 3] / 1000;
      v = v > INK_MAX ? INK_MAX : v;
    }
    w->put[i] = (int16_t)v;
  }

  const int16_t(*sub)[4] = p->va->levels;
  if (p->has_head && w->out->nozzle)
    sub = (const int16_t(*)[4])p->levels[w->out->nozzle(w->out->ctx) % BRJ_NOZZLES];
  memset(w->dots, 0, 4 * rb);
  const uint8_t *planes[4] = {0};
  for (int c = p->s.color ? 3 : 0; c >= 0; c--) { // table order K, C, M, Y
    int plane = (c + 3) & 3;                       // stream order C, M, Y, K
    uint8_t *o = w->dots + (size_t)plane * rb;
    if (!diffuse(&w->d, p->va, c, w->put, plane, sub[c], l, r, o))
      continue;
    if (w->turned)
      mirror(o, rb);
    planes[p->s.color ? plane : 0] = o;
  }
  const brj_ink_row_t ink = {w->ink, l, r, w->d.back};
  w->d.phase = (w->d.phase + 1) % 3;
  w->d.back = !w->d.back;
  p->noise_row++;
  return w->out->row(w->out->ctx, planes, &ink);
}

static bool plain_bands(brj_plain_t *p, work_t *w) {
  const unsigned lines = p->s.src_height & ~1u, band = p->s.band_lines;
  const unsigned count = (lines + band - 1) / band;
  const uint8_t *none[4] = {0};
  for (unsigned n = 0; n < count; n++) {
    // A turned page is cut into the same bands and printed from its last.
    unsigned b = w->turned ? count - 1 - n : n, top = b * band;
    unsigned end = b == count - 1 ? lines : top + band, l, r;
    if (!brj_page_extent(w->page, top, end, &l, &r)) {
      for (unsigned i = 0; i < (end - top) / 2; i++)
        if (!w->out->row(w->out->ctx, none, NULL))
          return false;
      continue;
    }
    for (unsigned i = 0; i < (end - top) / 2; i++) {
      if (!plain_row(p, w, w->turned ? end - 1 - 2 * i : top + 2 * i, l, r))
        return false;
      if (!i) { // of the line above, only this band's stretch is ever kept
        memset(w->prev, 0, 4 * (size_t)l * sizeof *w->prev);
        memset(w->prev + 4 * (size_t)r, 0,
               4 * (size_t)(p->s.src_width - r) * sizeof *w->prev);
      }
    }
  }
  return true;
}

bool brj_plain_page(brj_plain_t *p, const brj_page_t *page, bool turned,
                    const brj_kernel_out_t *out) {
  const size_t n = p->s.src_width, elen = 3 * n + SEED_PAD;
  int16_t *mem = calloc(16 * n + 4 * elen, sizeof *mem);
  uint8_t *bytes = malloc(3 * n + 4 * p->s.row_bytes);
  work_t w = {.page = page, .turned = turned, .out = out};
  bool ok = mem && bytes;
  if (ok) {
    w.rgb = bytes, w.dots = bytes + 3 * n;
    w.prev = mem, w.even = mem + 4 * n, w.ink = mem + 8 * n, w.put = mem + 12 * n;
    for (int c = 0; c < 4; c++)
      w.d.err[c] = mem + 16 * n + (size_t)c * elen;
    for (size_t i = 0; i < 3 * n + 12; i++)
      w.d.err[1][i] = brj_plain_seed[i & 255];
    ok = plain_bands(p, &w);
  }
  free(mem);
  free(bytes);
  return ok;
}
