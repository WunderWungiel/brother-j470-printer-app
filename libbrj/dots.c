// SPDX-License-Identifier: GPL-3.0-or-later
// Tests: tests/test_dots.c, and byte for byte against captures of the Windows
// driver in tests/tools/test_windows_exact.py.
//
// Integer widths, truncations and evaluation order follow Brother's code:
// changing any of them changes dots.
#include "dots.h"

#include "filters.h"
#include "ink.h"

#include <stdlib.h>
#include <string.h>

enum { INK_MAX = 1023, SEED_PAD = 64 };

struct brj_dots_s {
  brj_hbp_settings_t s;
  brj_ink_t ink;
  brj_ink_use_t use;
  unsigned across;           // dots per pixel along a row
  bool smooth;               // a row takes two page lines, mixed with the one above
  bool twice;                // two rows per page line, there and back
  int noise_max;
  bool correct_nozzles;
  int16_t sub[BRJ_NOZZLES][4][4];
  uint16_t threshold[4][256][4]; // KCMY, tile value, size - 1
  int droplet[4];            // K, C, M, Y, thousandths; 0 = as is
  unsigned noise_row, drift; // carried from page to page
};

// The first part of a threshold ramp uses integer interpolation. After
// crossing the next threshold, the driver switches to single precision
// and aims for the largest dot. The first ramp starts at 1, never 0.
static void dither_init(brj_dots_t *p) {
  unsigned sizes = p->s.levels;
  for (int c = 0; c < 4; c++) {
    const brj_level_t *lv = &brj_dither_levels[sizes == 4][c];
    for (unsigned k = 0; k < sizes; k++) {
      int start = lv->th[k], span = lv->sub[k] - start;
      int next = k + 1 < sizes ? lv->th[k + 1] : lv->sub[k];
      for (int b = 0; b < 256; b++) {
        int value = start + span * b / 255;
        if (value > next) {
          float split = (float)(next - start) / (float)span;
          float slope = (float)(lv->sub[sizes - 1] - start - (k == 0)) /
                        ((1.0f - split) * 255.0f);
          value = (int)(slope * ((float)b - split * 255.0f) + (float)start);
        }
        p->threshold[c][b][k] = (uint16_t)(value + (k == 0));
      }
    }
  }
}

static bool dither(const brj_dots_t *p, int c, const int16_t (*ink)[4],
                   int plane, const int16_t sub[4], unsigned l, unsigned r,
                   uint8_t *out) {
  // The head factors are in the printer's size order (3, 2, 1, 4).
  static const int order[] = {2, 1, 0, 3};
  unsigned scale[4];
  for (unsigned i = 0; i < p->s.levels; i++)
    scale[i] = sub ? (unsigned)sub[order[i]] * 16384 / 1023 : 16384;
  unsigned y = p->noise_row & 127, bits = p->s.bits, last = 8 / bits - 1;
  bool any = false;
  for (unsigned x = l; x < r; x++) {
    unsigned v = (unsigned)ink[x / p->across][plane];
    if (!v)
      continue;
    unsigned u = x & 127;
    unsigned pos = c == 0 ? y * 128 + u : c == 1 ? y * 128 + 127 - u
                      : (127 - u) * 128 + (c == 2 ? y : 127 - y);
    const uint16_t *th = p->threshold[c][brj_dither_tile[pos]];
    unsigned q = p->s.levels;
    while (q && v < (th[q - 1] * scale[q - 1] >> 14))
      q--;
    if (q) {
      out[x / (last + 1)] |= (uint8_t)(q << (last - (x & last)) * bits);
      any = true;
    }
  }
  return any;
}

void brj_dots_free(brj_dots_t *p) { free(p); }

brj_dots_t *brj_dots_new(const brj_hbp_settings_t *s, const brj_head_t *head) {
  const brj_ink_set_t *set = s && s->layout.valid && s->band_lines ? brj_ink_set_for(s) : NULL;
  if (!set)
    return NULL;
  brj_dots_t *p = calloc(1, sizeof *p);
  if (!p)
    return NULL;
  p->s = *s;
  brj_ink_init(&p->ink, set);
  p->use = !s->color ? BRJ_INK_BLACK : s->grey ? BRJ_INK_GREY : BRJ_INK_COLOR;
  p->across = s->x_dpi / s->src_dpi;
  p->smooth = s->mode == BRJ_MODE_NORMAL;
  p->twice = s->y_dpi > s->src_dpi;
  p->noise_max = p->twice ? 0x5FF : 0xFF;
  if (s->dither)
    dither_init(p);
  // The photo kernel fills a separate set of nozzle weights but diffuses
  // with the original levels. Only Normal and Draft use the adjusted ones.
  if (head && (s->mode == BRJ_MODE_NORMAL || s->mode == BRJ_MODE_DRAFT)) {
    int16_t base[4][4];
    for (int c = 0; c < 4; c++)
      for (int k = 0; k < 4; k++)
        base[c][k] = s->dither ? INK_MAX : set->level[c].sub[k];
    p->correct_nozzles = true;
    brj_head_levels(head, 0, s->levels,
                    (const int16_t(*)[4])base, p->sub);
  }
  if (head && s->mode != BRJ_MODE_DRAFT) {
    // No droplet factor may push a full ink curve past full scale. Brother's
    // Draft leaves the droplets alone.
    for (int c = 0; c < 4; c++) {
      unsigned end = (c ? set->cmy : set->k)[255];
      if (!end) // e.g. glossy paper has no black ink curve
        continue;
      int cap = (int)(65535000u / end);
      p->droplet[c] = head->droplet[c] < cap ? head->droplet[c] : cap;
    }
  }
  return p;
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
  return brj_ink_noise[y * 256 + x];
}

typedef struct {
  int16_t *err[4]; // 3 interleaved error rows per plane, K, C, M, Y
  unsigned phase, noise_row, drift;
  bool back;       // from right to left
} diffusion_t;

// One row of plane c over dots [l, r). Returns true if any dot was placed.
static bool diffuse(const diffusion_t *d, const brj_dots_t *p, int c,
                    const int16_t (*ink)[4], int out_plane, const int16_t sub[4],
                    unsigned l, unsigned r, uint8_t *out) {
  static const int above1[3] = {1, -2, 1}, above2[3] = {2, -1, -1};
  static const int start[3] = {6, 8, 7};
  const int pb = above1[d->phase], pa = above2[d->phase];
  const bool back = d->back;
  const int dir = back ? -1 : 1, s3 = 3 * dir;
  const brj_level_t *lv = &p->ink.set->level[c];
  const int sizes = (int)p->s.levels, shift = p->ink.set->noise_shift;
  const unsigned across = p->across, bits = p->s.bits, last = 8 / bits - 1;
  bool any = false;
  for (unsigned n = 0; n < r - l; n++) {
    unsigned x = back ? r - 1 - n : l + n;
    int16_t *e = d->err[c] + start[d->phase] + 3 * (size_t)x;
    int val = ink[x / across][out_plane];
    int sum = (int16_t)((e[pb] + e[-s3]) * 2 + e[pa] + e[3 + pb] + e[-3 + pb] +
                        e[-2 * s3]);
    int t = (int16_t)((sum >> 3) + val);
    if (t < floor_for(val))
      t = (int16_t)(brj_ink_noise[d->drift] / 8 + floor_for(val));

    int nz = noise(c, d->noise_row, 255 - x);
    if (noise(c, d->noise_row, x) < 0x50)
      nz = (nz >> 5) + 2;
    else {
      nz = (nz >> shift) + 0x82;
      if (nz < 2)
        nz = 2;
    }
    nz = 4 * (nz > p->noise_max ? p->noise_max : nz);

    if (val == 0) {
      if (++t >= nz)
        t -= lv->blank;
    } else {
      int q = sizes;
      while (q > 0 && t < lv->th[q - 1] + nz)
        q--;
      if (q) {
        t -= sub[q - 1];
        out[x / (last + 1)] |= (uint8_t)((unsigned)q << (last - (x & last)) * bits);
        any = true;
      }
      if (t > val)
        t = val;
    }
    *e = (int16_t)t;
  }
  return any;
}

static uint8_t turn(uint8_t v, unsigned bits) {
  v = (uint8_t)(v >> 4 | v << 4);
  return bits == 4 ? v : (uint8_t)((v >> 2 & 0x33) | (v << 2 & 0xCC));
}

// Mirrors a row of n bytes.
static void mirror(uint8_t *row, size_t n, unsigned bits) {
  for (size_t i = 0; i < (n + 1) / 2; i++) {
    uint8_t a = row[i], b = row[n - 1 - i];
    row[i] = turn(b, bits);
    row[n - 1 - i] = turn(a, bits);
  }
}

typedef struct {
  const brj_page_t *page;
  bool turned;
  const brj_kernel_out_t *out;
  diffusion_t d;
  uint8_t *rgb, *dots;
  // Per pixel: the page line above, the upper line, the row's ink, and that
  // corrected for the head's droplets.
  int16_t (*prev)[4], (*even)[4], (*ink)[4], (*put)[4];
} work_t;

static void ink_line(const brj_dots_t *p, work_t *w, unsigned y, unsigned l,
                     unsigned r, int16_t (*out)[4]) {
  brj_page_rgb(w->page, y, l, r, w->rgb);
  brj_ink_line(&p->ink, p->use, w->rgb, r - l, out + l);
}

// One row of dots from the ink in w->put.
static bool emit(brj_dots_t *p, work_t *w, unsigned l, unsigned r) {
  const size_t rb = p->s.row_bytes;
  int16_t own[4][4];
  const int16_t(*sub)[4] = (const int16_t(*)[4])own;
  for (int c = 0; c < 4; c++)
    memcpy(own[c], p->ink.set->level[c].sub, sizeof own[c]);
  bool corrected = p->correct_nozzles && w->out->nozzle;
  if (corrected)
    sub = (const int16_t(*)[4])p->sub[w->out->nozzle(w->out->ctx) % BRJ_NOZZLES];
  w->d.drift = p->drift;
  w->d.noise_row = p->noise_row;
  memset(w->dots, 0, 4 * rb);
  const uint8_t *planes[4] = {0};
  for (int c = p->s.color ? 3 : 0; c >= 0; c--) { // table order K, C, M, Y
    int plane = (c + 3) & 3;                       // stream order C, M, Y, K
    uint8_t *o = w->dots + (size_t)plane * rb;
    const int16_t (*put)[4] = (const int16_t(*)[4])w->put;
    unsigned left = l * p->across, right = r * p->across;
    bool any = p->s.dither
                   ? dither(p, c, put, plane, corrected ? sub[c] : NULL, left, right, o)
                   : diffuse(&w->d, p, c, put, plane, sub[c], left, right, o);
    if (!any)
      continue;
    if (w->turned)
      mirror(o, rb, p->s.bits);
    planes[p->s.color ? plane : 0] = o;
  }
  const brj_ink_row_t ink = {&w->ink[0][0], l, r, w->d.back};
  w->d.phase = (w->d.phase + 1) % 3;
  w->d.back = !w->d.back;
  p->noise_row++;
  return w->out->row(w->out->ctx, planes, &ink);
}

// The rows of page line y, or of y and the one after it.
static bool line_rows(brj_dots_t *p, work_t *w, unsigned y, unsigned l,
                      unsigned r) {
  if (!w->d.back) // Brother also adds a table entry here, but it is never filled
    p->drift = (p->drift + 0xFF) & 1023;
  if (p->smooth) {
    ink_line(p, w, y, l, r, w->even);
    memcpy(w->ink + l, w->prev + l, (size_t)(r - l) * sizeof *w->ink);
    ink_line(p, w, w->turned ? y - 1 : y + 1, l, r, w->prev);
  } else {
    ink_line(p, w, y, l, r, w->ink);
  }
  for (unsigned x = l; x < r; x++)
    for (int i = 0; i < 4; i++) {
      int v = w->ink[x][i], f = p->droplet[(i + 1) & 3];
      if (p->smooth)
        v = (v + 2 * w->even[x][i] + w->prev[x][i]) / 4;
      w->ink[x][i] = (int16_t)v;
      if (f) {
        v = v * f / 1000;
        v = v > INK_MAX ? INK_MAX : v;
      }
      w->put[x][i] = (int16_t)v;
    }
  return emit(p, w, l, r) && (!p->twice || emit(p, w, l, r));
}

static bool bands(brj_dots_t *p, work_t *w) {
  const unsigned step = p->smooth ? 2 : 1;
  const unsigned lines = p->s.src_height / step * step, band = p->s.band_lines;
  const unsigned count = (lines + band - 1) / band;
  const uint8_t *none[4] = {0};
  for (unsigned n = 0; n < count; n++) {
    // A turned page is cut into the same bands and printed from its last.
    unsigned b = w->turned ? count - 1 - n : n, top = b * band;
    unsigned end = b == count - 1 ? lines : top + band, l, r;
    if (!brj_page_extent(w->page, top, end, &l, &r)) {
      for (unsigned i = 0; i < (end - top) / step * (p->twice ? 2 : 1); i++)
        if (!w->out->row(w->out->ctx, none, NULL))
          return false;
      continue;
    }
    for (unsigned i = 0; i < end - top; i += step) {
      if (!line_rows(p, w, w->turned ? end - 1 - i : top + i, l, r))
        return false;
      if (!i) { // of the line above, only this band's stretch is ever kept
        memset(w->prev, 0, (size_t)l * sizeof *w->prev);
        memset(w->prev + r, 0, (size_t)(p->s.src_width - r) * sizeof *w->prev);
      }
    }
  }
  return true;
}

bool brj_dots_page(brj_dots_t *p, const brj_page_t *page, bool turned,
                   const brj_kernel_out_t *out) {
  const size_t n = p->s.src_width, dots = n * p->across, elen = 3 * dots + SEED_PAD;
  int16_t(*ink)[4] = calloc(4 * n, sizeof *ink);
  int16_t *err = calloc(4 * elen, sizeof *err);
  uint8_t *bytes = malloc(3 * n + 4 * p->s.row_bytes);
  brj_page_t *changed = NULL;
  bool ok = ink && err && bytes && brj_filter_page(&p->s, page, &changed);
  if (changed)
    page = changed;
  if (ok) {
    work_t w = {.page = page, .turned = turned, .out = out,
                .rgb = bytes, .dots = bytes + 3 * n,
                .prev = ink, .even = ink + n, .ink = ink + 2 * n, .put = ink + 3 * n};
    for (int c = 0; c < 4; c++)
      w.d.err[c] = err + (size_t)c * elen;
    for (size_t i = 0; i < 3 * dots + 12; i++)
      w.d.err[1][i] = brj_ink_seed[i & 255];
    ok = bands(p, &w);
  }
  brj_page_free(changed);
  free(ink);
  free(err);
  free(bytes);
  return ok;
}
