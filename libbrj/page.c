// SPDX-License-Identifier: GPL-3.0-or-later
#include "page.h"

#include <stdlib.h>
#include <string.h>

typedef struct {
  unsigned x0, n; // first stored pixel, count
  uint8_t *px;
} span_t;

struct brj_page_s {
  unsigned w, h, dpi, ch, lines;
  span_t *rows; // h
  int x, y;     // the area
  unsigned area_dpi, area_w, area_h;
  bool landscape;
};

brj_page_t *brj_page_new(unsigned width, unsigned height, unsigned dpi,
                         unsigned channels) {
  if (!width || !height || (dpi != 300 && dpi != 600) ||
      (channels != 1 && channels != 3))
    return NULL;
  brj_page_t *p = calloc(1, sizeof *p);
  if (!p)
    return NULL;
  p->w = width, p->h = height, p->dpi = dpi, p->ch = channels;
  p->rows = calloc(height, sizeof *p->rows);
  if (!p->rows) {
    free(p);
    return NULL;
  }
  brj_page_area(p, 0, 0, dpi, width, height);
  return p;
}

void brj_page_free(brj_page_t *p) {
  if (!p)
    return;
  for (unsigned i = 0; i < p->h; i++)
    free(p->rows[i].px);
  free(p->rows);
  free(p);
}

void brj_page_set_landscape(brj_page_t *p) { p->landscape = true; }

bool brj_page_landscape(const brj_page_t *p) { return p->landscape; }

bool brj_page_line(brj_page_t *p, const uint8_t *line) {
  if (p->lines >= p->h)
    return true;
  span_t *s = &p->rows[p->lines++];
  size_t a = 0, b = (size_t)p->w * p->ch;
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

void brj_page_area(brj_page_t *p, int x, int y, unsigned dpi, unsigned width,
                   unsigned height) {
  p->x = x, p->y = y;
  p->area_dpi = dpi, p->area_w = width, p->area_h = height;
}

// Input line y, pixels from x on, repeated `times`, into rgb[0 .. 3n).
static void input(const brj_page_t *p, long y, long x, unsigned times,
                  size_t n, uint8_t *rgb) {
  memset(rgb, 0xFF, 3 * n);
  if (y < 0 || y >= (long)p->h || !p->rows[y].px)
    return;
  const span_t *s = &p->rows[y];
  // Output pixel i shows input pixel (x + i) / times.
  long first = (long)s->x0 * times - x, end = ((long)s->x0 + s->n) * times - x;
  if (first < 0)
    first = 0;
  if (end > (long)n)
    end = (long)n;
  for (long i = first; i < end; i++) {
    const uint8_t *px = s->px + (size_t)((x + i) / times - s->x0) * p->ch;
    rgb[3 * i] = px[0];
    rgb[3 * i + 1] = p->ch == 3 ? px[1] : px[0];
    rgb[3 * i + 2] = p->ch == 3 ? px[2] : px[0];
  }
}

void brj_page_rgb(const brj_page_t *p, unsigned y, unsigned l, unsigned r,
                  uint8_t *rgb) {
  long ay = (long)p->y + y, ax = (long)p->x + l;
  size_t n = r - l;
  if (p->area_dpi >= p->dpi) {
    unsigned times = p->area_dpi / p->dpi;
    input(p, ay < 0 ? -1 : ay / times, ax, times, n, rgb);
    return;
  }
  uint8_t in[2][6 * 256];
  for (size_t at = 0; at < n; at += 256) {
    size_t k = n - at < 256 ? n - at : 256;
    long x = 2 * (ax + (long)at);
    input(p, 2 * ay, x, 1, 2 * k, in[0]);
    input(p, 2 * ay + 1, x, 1, 2 * k, in[1]);
    for (size_t i = 0; i < k; i++)
      for (size_t c = 0; c < 3; c++)
        rgb[3 * (at + i) + c] =
            (uint8_t)((in[0][6 * i + c] + in[0][6 * i + 3 + c] +
                       in[1][6 * i + c] + in[1][6 * i + 3 + c] + 2) / 4);
  }
}

static bool white(const brj_page_t *p, unsigned y, unsigned x) {
  uint8_t rgb[3];
  brj_page_rgb(p, y, x, x + 1, rgb);
  return (rgb[0] & rgb[1] & rgb[2]) == 0xFF;
}

bool brj_page_extent(const brj_page_t *p, unsigned top, unsigned end,
                     unsigned *l, unsigned *r) {
  *l = p->area_w, *r = 0;
  for (unsigned y = top; y < end; y++) {
    // Where the stored stretches of the input lines under y begin and end.
    long ay = (long)p->y + y, lo = p->area_w, hi = 0;
    bool half = p->area_dpi < p->dpi;
    for (int k = 0; k < (half ? 2 : 1); k++) {
      long in = half ? 2 * ay + k : ay * (long)p->dpi / (long)p->area_dpi;
      if (ay < 0 || in >= (long)p->h || !p->rows[in].px)
        continue;
      const span_t *s = &p->rows[in];
      long a = (long)s->x0 * p->area_dpi / p->dpi - p->x;
      long b = (((long)s->x0 + s->n) * p->area_dpi + p->dpi - 1) / p->dpi - p->x;
      lo = a < lo ? a : lo;
      hi = b > hi ? b : hi;
    }
    lo = lo < 0 ? 0 : lo;
    hi = hi > (long)p->area_w ? (long)p->area_w : hi;
    // The area can cut a stretch at a white pixel, and averages can be white.
    while (lo < hi && lo < (long)*l && white(p, y, (unsigned)lo))
      lo++;
    while (hi > lo && hi > (long)*r && white(p, y, (unsigned)hi - 1))
      hi--;
    if (lo >= hi)
      continue;
    if (lo < (long)*l)
      *l = (unsigned)lo;
    if (hi > (long)*r)
      *r = (unsigned)hi;
  }
  return *r > *l;
}
