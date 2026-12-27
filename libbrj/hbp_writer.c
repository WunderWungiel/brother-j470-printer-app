// SPDX-License-Identifier: GPL-3.0-or-later
// HBP stream writer and pass scheduler. Stream grammar: docs/protocol/hbp.md
// §4; pass placement, feeds and page-out: §7.2-7.4. Where hbp.md §5 lists a
// rule as open, the choice is commented where it is made and pinned by
// tests/test_hbp_writer.c and tests/tools/test_hbp_encoder.py.
//
// Raster row k of a page sits at feed position y = y0 + step * k. A pass at
// position p prints its nozzle row r at p + 80 r. Plain bordered passes are
// placed on the fly (each starts on the first inked line after the previous
// pass). Every other mode uses a fixed list of candidate passes per page;
// a line goes to the latest candidate that covers it, and candidates that
// end up with no ink are not emitted.
#include "hbp_writer.h"

#include "hbp_compress.h"

#include <stdlib.h>
#include <string.h>

#define NOZZLE_PITCH 80u
#define OBUF_SIZE 65536u
#define MAX_FEED 0x7FFFu

// ZONE_RAMP_IN: HQ borderless ramp-in pass; takes any line it covers.
enum { ZONE_ANY, ZONE_BAND, ZONE_HALF, ZONE_RAMP_IN };

typedef struct {
  unsigned pos, max_r; // max_r: highest nozzle row this pass may use
  uint8_t zone;        // plain borderless: band (y < Zb) or half-band (y >= Zb)
} cand_t;

typedef struct {
  unsigned pos;
  uint8_t **data; // slots entries, NULL = Z; allocated on first row
  uint16_t *len;
  size_t nrows;   // input rows held
  bool color_ink; // any C, M or Y row
} pass_t;

typedef enum { SCHED_PLAIN_BORDERED, SCHED_STATIC } sched_t;
typedef enum { LADDER_PLAIN, LADDER_1015, LADDER_2030, LADDER_HQ_BORDERLESS } ladder_t;

struct brj_hbp_writer_s {
  const brj_hbp_settings_t *s;
  brj_write_fn fn;
  void *ctx;
  bool failed, in_page;

  unsigned np, rpp, slots; // planes, rows per pass, slots per pass
  size_t rb;               // bytes per row and plane
  unsigned y0, step, max_rows, T;
  sched_t sched;
  ladder_t ladder;
  unsigned ramp_out_from; // LADDER_HQ_BORDERLESS: 455-unit zone start
  bool final_zero_feed;   // HQ borderless: Brother writes "F 0" at T_end

  // Per page.
  unsigned k;          // next raster row
  unsigned cur;        // feed position written so far
  bool any_pass;       // a pass was written on this page
  unsigned last_pos;   // position of the last written pass
  size_t buffered;     // input rows held
  pass_t open;         // SCHED_PLAIN_BORDERED: the open pass
  bool has_open;
  cand_t *cands;       // SCHED_STATIC
  pass_t *pend;        // one per candidate
  size_t num_cands, cand_cap, next_flush, num_started;

  uint8_t *cbuf; // compression scratch
  uint8_t obuf[OBUF_SIZE];
  size_t olen;
};

// --- output ------------------------------------------------------------------

static bool flush_out(brj_hbp_writer_t *w) {
  if (w->failed)
    return false;
  if (w->olen && !w->fn(w->ctx, w->obuf, w->olen))
    w->failed = true;
  w->olen = 0;
  return !w->failed;
}

static bool put(brj_hbp_writer_t *w, const void *buf, size_t len) {
  if (w->failed)
    return false;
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

static bool put1(brj_hbp_writer_t *w, uint8_t a) { return put(w, &a, 1); }

static bool put_u16(brj_hbp_writer_t *w, uint8_t cmd, unsigned v) {
  uint8_t b[3] = {cmd, (uint8_t)(v & 0xFF), (uint8_t)(v >> 8)};
  return put(w, b, 3);
}

static const uint8_t esc_bar[] = {0x1B, 0x7C, 0x01, 0x00, 0x0C};
static const uint8_t esc_at[] = {0x1B, 0x40};

static bool write_nuls(brj_write_fn fn, void *ctx, size_t n) {
  static const uint8_t z[1024];
  while (n) {
    size_t k = n < sizeof z ? n : sizeof z;
    if (!fn(ctx, z, k))
      return false;
    n -= k;
  }
  return true;
}

bool brj_hbp_write_prologue(brj_write_fn fn, void *ctx) {
  return fn && write_nuls(fn, ctx, 4608) && fn(ctx, esc_bar, sizeof esc_bar) &&
         fn(ctx, esc_at, sizeof esc_at);
}

bool brj_hbp_write_epilogue(brj_write_fn fn, void *ctx) {
  return fn && fn(ctx, esc_at, sizeof esc_at);
}

// --- feeds -------------------------------------------------------------------

static unsigned umin(unsigned a, unsigned b) { return a < b ? a : b; }

// Largest F that Brother's driver would write at position cur (hbp.md §4.3,
// captures): plain splits at 0x7FFF, HQ steps along its pass ladder.
static unsigned feed_chunk(const brj_hbp_writer_t *w, unsigned cur,
                           unsigned left) {
  switch (w->ladder) {
  case LADDER_1015:
    return umin(1015, left);
  case LADDER_2030:
    return umin(2030, left);
  case LADDER_HQ_BORDERLESS:
    if (cur < 13015)
      return umin(13015 - cur, left);
    if (cur < 16240)
      return umin(umin(215, 16240 - cur), left);
    if (cur < w->ramp_out_from)
      return umin(umin(1015, w->ramp_out_from - cur), left);
    return umin(455, left);
  case LADDER_PLAIN:
  default:
    return umin(MAX_FEED, left);
  }
}

static bool feed_to(brj_hbp_writer_t *w, unsigned target) {
  while (w->cur < target) {
    unsigned c = feed_chunk(w, w->cur, target - w->cur);
    if (!put_u16(w, 'F', c))
      return false;
    w->cur += c;
  }
  return !w->failed;
}

// --- passes ------------------------------------------------------------------

static void pass_clear(brj_hbp_writer_t *w, pass_t *p) {
  if (p->data) {
    for (unsigned i = 0; i < w->slots; i++)
      free(p->data[i]);
    free(p->data);
    free(p->len);
  }
  w->buffered -= p->nrows;
  memset(p, 0, sizeof *p);
}

// Stores one input row at nozzle r of p. Returns false on allocation failure.
static bool pass_store(brj_hbp_writer_t *w, pass_t *p, unsigned r,
                       const uint8_t *const *planes) {
  bool stored = false;
  for (unsigned i = 0; i < w->np; i++) {
    if (!planes[i] || (!planes[i][0] && !memcmp(planes[i], planes[i] + 1, w->rb - 1)))
      continue;
    size_t n = brj_hbp_compress_row(planes[i], w->rb, w->cbuf);
    if (!p->data) {
      p->data = calloc(w->slots, sizeof *p->data);
      p->len = calloc(w->slots, sizeof *p->len);
      if (!p->data || !p->len)
        return false;
    }
    unsigned slot = r * w->np + i;
    uint8_t *copy = malloc(n);
    if (!copy)
      return false;
    memcpy(copy, w->cbuf, n);
    free(p->data[slot]);
    p->data[slot] = copy;
    p->len[slot] = (uint16_t)n;
    if (w->np == 4 && i < 3)
      p->color_ink = true;
    stored = true;
  }
  if (stored) {
    p->nrows++;
    w->buffered++;
  }
  return true;
}

// Writes p (if it has ink) and releases it.
static bool pass_emit(brj_hbp_writer_t *w, pass_t *p) {
  bool ok = true;
  if (p->nrows) {
    const brj_hbp_settings_t *s = w->s;
    ok = feed_to(w, p->pos);
    // hbp.md §7.4: per-pass D only in plain colour with bidirectional on.
    if (ok && s->I == 0x41 && s->bidir) {
      uint8_t d[2] = {'D', p->color_ink ? 0xFF : 0x00};
      ok = put(w, d, 2);
    }
    static const uint8_t ivt[] = {'i', 'v', 'T', 0x32, 0x01}; // T 306
    ok = ok && put(w, ivt, sizeof ivt);
    for (unsigned i = 0; ok && i < w->slots; i++) {
      if (p->data[i]) {
        ok = put_u16(w, 'G', p->len[i]) && put(w, p->data[i], p->len[i]);
      } else {
        ok = put1(w, 'Z');
      }
    }
    if (ok) {
      w->any_pass = true;
      w->last_pos = p->pos;
    }
  }
  pass_clear(w, p);
  return ok && !w->failed;
}

// --- candidate lists ---------------------------------------------------------

static bool add_cand(brj_hbp_writer_t *w, unsigned pos, unsigned max_r,
                     uint8_t zone) {
  if (w->num_cands == w->cand_cap) {
    size_t nc = w->cand_cap ? w->cand_cap * 2 : 64;
    cand_t *c = realloc(w->cands, nc * sizeof *c);
    if (!c)
      return false;
    w->cands = c;
    w->cand_cap = nc;
  }
  w->cands[w->num_cands++] = (cand_t){pos, max_r, zone};
  return true;
}

// hbp.md §7.2. Positions are strictly increasing and never past T_end.
static bool build_cands(brj_hbp_writer_t *w) {
  const brj_hbp_settings_t *s = w->s;
  unsigned T = w->T, top = w->rpp - 1;
  bool ok = true;
  w->num_cands = 0;
  if (s->mode == BRJ_HBP_PLAIN && !s->borderless) { // envelopes
    for (unsigned p = 16800; ok && p <= T; p += 16800)
      ok = add_cand(w, p, top, ZONE_ANY);
  } else if (s->mode == BRJ_HBP_PLAIN) { // plain borderless
    unsigned zb = T - 8400;
    for (unsigned p = 12720; ok && p < zb; p += 16800)
      ok = add_cand(w, p, top, ZONE_BAND);
    for (unsigned p = zb; ok && p <= T; p += 8400)
      ok = add_cand(w, p, 104, ZONE_HALF);
  } else if (!s->borderless) { // HQ bordered
    bool transparency = s->hbp_media == 4;
    for (unsigned p = transparency ? 2030 : 1015; ok && p <= T; p += 2030)
      ok = add_cand(w, p, top, ZONE_ANY);
  } else { // HQ borderless: ramp-in, grid, ramp-out
    for (unsigned i = 0; ok && i < 8; i++)
      ok = add_cand(w, 13015 + 430 * i, top, ZONE_RAMP_IN);
    unsigned g = 13195 + 2 * 2030, last = 0;
    for (; ok && g + 9555 <= T; g += 2030)
      ok = add_cand(w, last = g, top, ZONE_ANY);
    unsigned p = last;
    w->ramp_out_from = last;
    if (T - last >= 10115) {
      p += 1470;
      w->ramp_out_from = last + 1015;
      ok = ok && add_cand(w, p, top, ZONE_ANY);
    }
    while (ok && p + 910 <= T)
      ok = add_cand(w, p += 910, top, ZONE_ANY);
  }
  if (!ok)
    return false;
  free(w->pend);
  w->pend = calloc(w->num_cands ? w->num_cands : 1, sizeof *w->pend);
  if (!w->pend)
    return false;
  for (size_t i = 0; i < w->num_cands; i++)
    w->pend[i].pos = w->cands[i].pos;
  w->next_flush = 0;
  w->num_started = 0;
  return true;
}

static bool covers(const cand_t *c, unsigned y) {
  unsigned d = y - c->pos;
  return y >= c->pos && d % NOZZLE_PITCH == 0 && d / NOZZLE_PITCH <= c->max_r;
}

// A ramp-in pass covering y, else the latest candidate covering y, or -1.
// The ramp-in rule reproduces bl-*-glossy: Brother prints the top ~0.2 in
// with the ramp-in alone, never with the grid passes that also reach it.
static long assign(brj_hbp_writer_t *w, unsigned y, unsigned zb) {
  while (w->num_started < w->num_cands && w->cands[w->num_started].pos <= y)
    w->num_started++;
  for (size_t i = w->next_flush;
       i < w->num_started && w->cands[i].zone == ZONE_RAMP_IN; i++)
    if (covers(&w->cands[i], y))
      return (long)i;
  unsigned span = NOZZLE_PITCH * (w->rpp - 1);
  for (size_t i = w->num_started; i-- > w->next_flush;) {
    const cand_t *c = &w->cands[i];
    unsigned d = y - c->pos;
    if (d > span)
      break;
    if (d % NOZZLE_PITCH || d / NOZZLE_PITCH > c->max_r)
      continue;
    if ((c->zone == ZONE_BAND && y >= zb) || (c->zone == ZONE_HALF && y < zb))
      continue;
    return (long)i;
  }
  return -1;
}

// Writes the candidates no later row can reach (all of them if y is NULL).
static bool flush_static(brj_hbp_writer_t *w, const unsigned *y) {
  while (w->next_flush < w->num_cands) {
    const cand_t *c = &w->cands[w->next_flush];
    if (y && c->pos + NOZZLE_PITCH * c->max_r > *y)
      break;
    if (!pass_emit(w, &w->pend[w->next_flush++]))
      return false;
  }
  return true;
}

// --- public API --------------------------------------------------------------

brj_hbp_writer_t *brj_hbp_writer_new(const brj_hbp_settings_t *s,
                                     brj_write_fn fn, void *ctx) {
  if (!s || !fn || !s->layout || !s->layout->valid || !s->feed_total ||
      !s->rows_per_pass || s->rows_per_pass > 210 || !s->bits)
    return NULL;
  size_t rb = (size_t)s->width_px * s->bits / 8;
  if (rb != s->layout->width_px / 2)
    return NULL;
  brj_hbp_writer_t *w = calloc(1, sizeof *w);
  if (!w)
    return NULL;
  w->s = s;
  w->fn = fn;
  w->ctx = ctx;
  w->rb = rb;
  w->np = s->color ? 4 : 1;
  w->rpp = s->rows_per_pass;
  w->slots = w->rpp * w->np;
  w->T = s->feed_total;
  w->cbuf = malloc(brj_hbp_compress_bound(rb));
  if (!w->cbuf) {
    free(w);
    return NULL;
  }
  if (s->mode == BRJ_HBP_PLAIN) {
    w->step = 80;
    w->max_rows = s->layout->height_px / 2;
    w->ladder = LADDER_PLAIN;
    bool wide = s->borderless || s->size->envelope;
    w->sched = wide ? SCHED_STATIC : SCHED_PLAIN_BORDERED;
    w->y0 = wide ? 16800 : 16720;
  } else {
    w->step = 10;
    w->max_rows = s->layout->height_px * 4;
    w->sched = SCHED_STATIC;
    bool transparency = s->hbp_media == 4;
    w->y0 = transparency ? 16170 : 16165;
    w->ladder = s->borderless ? LADDER_HQ_BORDERLESS
                              : transparency ? LADDER_2030 : LADDER_1015;
    w->final_zero_feed = s->borderless;
  }
  return w;
}

static void page_reset(brj_hbp_writer_t *w) {
  if (w->has_open)
    pass_clear(w, &w->open);
  w->has_open = false;
  if (w->pend)
    for (size_t i = 0; i < w->num_cands; i++)
      pass_clear(w, &w->pend[i]);
  w->num_cands = w->next_flush = w->num_started = 0;
  w->k = w->cur = w->last_pos = 0;
  w->any_pass = false;
  w->in_page = false;
}

bool brj_hbp_writer_page_begin(brj_hbp_writer_t *w, int side, bool rotated) {
  if (!w || w->failed || side < 0 || side > 2)
    return false;
  page_reset(w);
  if (w->sched == SCHED_STATIC && !build_cands(w)) {
    w->failed = true;
    return false;
  }
  const brj_hbp_settings_t *s = w->s;
  int16_t S[4];
  memcpy(S, s->layout->S, sizeof S);
  if (rotated) {
    int16_t t = S[0];
    S[0] = S[1];
    S[1] = t;
  }
  uint8_t h[64];
  size_t n = 0;
  h[n++] = 'R', h[n++] = s->R[0], h[n++] = s->R[1];
  h[n++] = 'I', h[n++] = s->I;
  h[n++] = 'M', h[n++] = 0x08;
  h[n++] = 'D', h[n++] = s->bidir ? 0x00 : 0xFF;
  h[n++] = 'N', h[n++] = 4, h[n++] = s->thickness;
  h[n++] = 'N', h[n++] = 5, h[n++] = s->hbp_media;
  h[n++] = 'P', h[n++] = s->P[0], h[n++] = s->P[1], h[n++] = s->P[2];
  h[n++] = 'T', h[n++] = 0x03;
  h[n++] = 's', h[n++] = s->layout->size_code;
  h[n++] = 'S';
  for (int i = 0; i < 4; i++) {
    uint16_t v = (uint16_t)S[i];
    h[n++] = (uint8_t)(v & 0xFF), h[n++] = (uint8_t)(v >> 8);
  }
  if (side) {
    h[n++] = '2', h[n++] = 'S', h[n++] = 0; // Normal
    h[n++] = '2', h[n++] = 'R', h[n++] = (uint8_t)side;
  }
  h[n++] = 'y', h[n++] = 0;
  h[n++] = 'U', h[n++] = 'S', h[n++] = 4, h[n++] = 0;
  memcpy(h + n, s->US, 4);
  n += 4;
  h[n++] = 'Y', h[n++] = 0, h[n++] = 0;
  h[n++] = 'X';
  static const uint8_t nuls[4610];
  uint8_t body_i[2] = {'I', s->I};
  bool ok = put(w, esc_bar, sizeof esc_bar) && put(w, h, n) &&
            put(w, nuls, sizeof nuls) && put(w, body_i, 2);
  w->in_page = ok;
  return ok;
}

static bool row_plain_bordered(brj_hbp_writer_t *w, unsigned y,
                               const uint8_t *const *planes) {
  unsigned span = NOZZLE_PITCH * (w->rpp - 1);
  bool inked = false;
  for (unsigned i = 0; planes && i < w->np; i++)
    if (planes[i])
      inked = true;
  if (inked && w->has_open && y > w->open.pos + span) {
    if (!pass_emit(w, &w->open))
      return false;
    w->has_open = false;
  }
  if (inked && !w->has_open) {
    // hbp.md §7.2: a pass starts on the first inked line.
    memset(&w->open, 0, sizeof w->open);
    w->open.pos = y;
    w->has_open = true;
  }
  if (inked &&
      !pass_store(w, &w->open, (y - w->open.pos) / NOZZLE_PITCH, planes)) {
    w->failed = true;
    return false;
  }
  if (w->has_open && w->open.nrows == 0) {
    // Every plane compressed to nothing: the row was blank after all.
    pass_clear(w, &w->open);
    w->has_open = false;
  }
  if (w->has_open && y >= w->open.pos + span) {
    if (!pass_emit(w, &w->open))
      return false;
    w->has_open = false;
  }
  return true;
}

bool brj_hbp_writer_row(brj_hbp_writer_t *w, const uint8_t *const *planes) {
  if (!w || w->failed || !w->in_page)
    return false;
  if (w->k >= w->max_rows) // below the imageable area: dropped
    return true;
  unsigned y = w->y0 + w->step * w->k++;
  if (w->sched == SCHED_PLAIN_BORDERED)
    return row_plain_bordered(w, y, planes);

  bool inked = false;
  for (unsigned i = 0; planes && i < w->np; i++)
    if (planes[i])
      inked = true;
  if (inked) {
    long c = assign(w, y, w->T - 8400);
    if (c >= 0 &&
        !pass_store(w, &w->pend[c], (y - w->cands[c].pos) / NOZZLE_PITCH,
                    planes)) {
      w->failed = true;
      return false;
    }
  }
  return flush_static(w, &y);
}

unsigned brj_hbp_writer_next_nozzle(brj_hbp_writer_t *w) {
  if (!w || !w->in_page || w->k >= w->max_rows)
    return 0;
  unsigned y = w->y0 + w->step * w->k;
  if (w->sched == SCHED_PLAIN_BORDERED) {
    // These passes use nozzles 1..209 (Brother's pass table; P[1] = 1).
    bool same = w->has_open && y <= w->open.pos + NOZZLE_PITCH * (w->rpp - 1);
    return 1 + (same ? (y - w->open.pos) / NOZZLE_PITCH : 0);
  }
  long c = assign(w, y, w->T - 8400);
  return c < 0 ? 0 : (y - w->cands[c].pos) / NOZZLE_PITCH;
}

bool brj_hbp_writer_page_end(brj_hbp_writer_t *w) {
  if (!w || w->failed || !w->in_page)
    return false;
  bool ok = true;
  if (w->sched == SCHED_PLAIN_BORDERED) {
    if (w->has_open) {
      ok = pass_emit(w, &w->open);
      w->has_open = false;
    }
    // hbp.md §7.3: no page-out feed when the last band reaches past T_end.
    if (ok && (!w->any_pass ||
               w->last_pos + NOZZLE_PITCH * w->rpp <= w->T))
      ok = feed_to(w, w->T);
  } else {
    ok = flush_static(w, NULL) && feed_to(w, w->T);
    if (ok && w->final_zero_feed && w->any_pass && w->last_pos == w->T)
      ok = put_u16(w, 'F', 0);
  }
  ok = ok && put1(w, 0x0C) && flush_out(w);
  w->in_page = false;
  if (!ok)
    w->failed = true;
  return ok;
}

size_t brj_hbp_writer_buffered_rows(const brj_hbp_writer_t *w) {
  return w ? w->buffered : 0;
}

void brj_hbp_writer_free(brj_hbp_writer_t *w) {
  if (!w)
    return;
  page_reset(w);
  free(w->pend);
  free(w->cands);
  free(w->cbuf);
  free(w);
}
