// SPDX-License-Identifier: GPL-3.0-or-later
// Bilinear, in steps of 1/256 pixel. Pixel centres are compared, so the middle
// of the page stays in the middle.
#include "enlarge.h"

#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  uint32_t first;  // input pixel, or line
  uint16_t second; // share of the one after it, 0..256
} place_t;

struct brj_enlarge_s {
  unsigned in_w, in_h, out_w, out_h, ch;
  double scale;
  unsigned next_in, next_out;
  place_t *across;       // of each output pixel
  uint8_t *before, *now; // the last two input lines
  uint8_t *out;
};

static place_t place(double scale, unsigned in, unsigned out, unsigned i) {
  double at = (i + 0.5 - out / 2.0) / scale + in / 2.0 - 0.5;
  if (at <= 0)
    return (place_t){0, 0};
  if (at >= in - 1)
    return (place_t){in - 1, 0};
  long steps = lround(at * 256);
  return (place_t){(uint32_t)(steps / 256), (uint16_t)(steps % 256)};
}

void brj_enlarge_free(brj_enlarge_t *e) {
  if (!e)
    return;
  free(e->across);
  free(e->before);
  free(e->now);
  free(e->out);
  free(e);
}

brj_enlarge_t *brj_enlarge_new(unsigned in_w, unsigned in_h, unsigned out_w,
                               unsigned out_h, unsigned channels) {
  if (!in_w || !in_h || out_w < in_w || out_h < in_h ||
      (channels != 1 && channels != 3))
    return NULL;
  brj_enlarge_t *e = calloc(1, sizeof *e);
  if (!e)
    return NULL;
  e->in_w = in_w, e->in_h = in_h, e->out_w = out_w, e->out_h = out_h;
  e->ch = channels;
  e->scale = fmax((double)out_w / in_w, (double)out_h / in_h);
  e->across = malloc(out_w * sizeof *e->across);
  e->before = malloc((size_t)in_w * channels);
  e->now = malloc((size_t)in_w * channels);
  e->out = malloc((size_t)out_w * channels);
  if (!e->across || !e->before || !e->now || !e->out) {
    brj_enlarge_free(e);
    return NULL;
  }
  for (unsigned i = 0; i < out_w; i++)
    e->across[i] = place(e->scale, in_w, out_w, i);
  return e;
}

// One output line: `down` / 256 of the way from input line a to b.
static void mix(brj_enlarge_t *e, const uint8_t *a, const uint8_t *b, unsigned down) {
  const unsigned ch = e->ch;
  uint8_t *out = e->out;
  for (unsigned i = 0; i < e->out_w; i++) {
    const unsigned right = e->across[i].second;
    const size_t l = (size_t)e->across[i].first * ch, r = right ? l + ch : l;
    for (unsigned k = 0; k < ch; k++) {
      unsigned top = a[l + k] * (256 - right) + a[r + k] * right;
      unsigned bottom = b[l + k] * (256 - right) + b[r + k] * right;
      *out++ = (uint8_t)((top * (256 - down) + bottom * down + 32768) >> 16);
    }
  }
}

bool brj_enlarge_line(brj_enlarge_t *e, const uint8_t *line,
                      brj_enlarge_emit_fn emit, void *ctx) {
  if (e->next_in >= e->in_h)
    return false;
  uint8_t *old = e->before;
  e->before = e->now;
  e->now = old;
  memcpy(e->now, line, (size_t)e->in_w * e->ch);
  const unsigned y = e->next_in++;
  for (; e->next_out < e->out_h; e->next_out++) {
    const place_t p = place(e->scale, e->in_h, e->out_h, e->next_out);
    if (p.first + (p.second > 0) > y)
      break; // needs a later line
    const uint8_t *first = p.first == y ? e->now : e->before;
    mix(e, first, p.second ? e->now : first, p.second);
    if (!emit(ctx, e->out))
      return false;
  }
  return true;
}
