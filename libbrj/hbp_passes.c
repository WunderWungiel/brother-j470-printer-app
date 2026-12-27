// SPDX-License-Identifier: GPL-3.0-or-later
// Pass engine (docs/protocol/hbp.md §7.0). Rows arrive top to bottom, one
// every `unit`; each belongs to exactly one of the next `passes` passes. A
// pass is sent as soon as its last row has arrived.
#include "hbp_passes.h"

#include "hbp_compress.h"
#include "plain_tables.h"

#include <stdlib.h>
#include <string.h>

enum { PITCH = 80, MAX_FEED = 0x7FFF, MAX_PASSES = 20, CHUNK_ROWS = 32 };

// 209, 207 and 203 nozzles: numbers without a common factor with the spacing
// of the passes, so that every row is reached once.
static const brj_pass_layout_t
    normal = {BRJ_PASS_FOLLOW, 209, 80, 1, 1, 1, 209, 16720, 209, 0, 0, 0, 0, 0},
    normal_envelope = {BRJ_PASS_GROUP, 210, 80, 1, 1, 0, 209, 16800, 210, 0, 0, 0, 0, 0},
    normal_borderless = {BRJ_PASS_RAMP, 210, 80, 1, 1, 0, 209, 16800, 159, 0, 105, 315, 5, 104},
    photo = {BRJ_PASS_GRID, 207, 20, 4, 1, 3, 209, 16500, 207, 0, 0, 0, 0, 0},
    photo_envelope = {BRJ_PASS_GROUP, 210, 20, 4, 1, 0, 209, 16740, 837, 0, 0, 0, 0, 0},
    photo_borderless = {BRJ_PASS_RAMP, 207, 20, 4, 1, 0, 206, 16500, 627, 67, 55, 423, 15, 104},
    fine = {BRJ_PASS_GRID, 203, 10, 8, 2, 7, 209, 16170, 203, 0, 0, 0, 0, 0},
    fine_borderless = {BRJ_PASS_RAMP, 203, 10, 8, 2, 0, 202, 16170, 1211, 59, 59, 847, 31, 104},
    fine16 = {BRJ_PASS_GRID, 203, 5, 16, 4, 7, 209, 16165, 203, 0, 0, 0, 0, 0},
    fine16_borderless = {BRJ_PASS_RAMP, 203, 5, 16, 4, 0, 202, 16165, 2603, 43, 91, 2017, 69, 90},
    best = {BRJ_PASS_GRID, 209, 4, 20, 5, 1, 209, 16644, 209, 0, 0, 0, 0, 0},
    best_borderless = {BRJ_PASS_RAMP, 209, 4, 20, 5, 0, 208, 16644, 3249, 49, 49, 2119, 79, 104};

const brj_pass_layout_t *brj_pass_layout(brj_mode_t mode, bool borderless,
                                         bool envelope, bool interlaced) {
  switch (mode) {
  case BRJ_MODE_DRAFT:
  case BRJ_MODE_NORMAL:
    return borderless ? &normal_borderless : envelope ? &normal_envelope : &normal;
  case BRJ_MODE_PHOTO:
  case BRJ_MODE_SMALL:
    return borderless ? &photo_borderless : envelope ? &photo_envelope : &photo;
  case BRJ_MODE_FINE:
    if (interlaced)
      return borderless ? &fine16_borderless : &fine16;
    return borderless ? &fine_borderless : &fine;
  case BRJ_MODE_BEST:
    return borderless ? &best_borderless : &best;
  }
  return NULL;
}

typedef struct {
  uint8_t pass, nozzle; // pass: 0 = the next one to be sent
} slot_t;

typedef struct {
  unsigned feed;  // rows fed before the pass
  unsigned count; // rows that arrive before it is sent
  slot_t *slots;  // where each of them goes
} phase_t;

typedef struct {
  uint8_t *data; // the rows as sent, from the first with ink on
  size_t len, cap;
  unsigned lead;  // Z before data
  unsigned count; // rows * planes so far, lead included
} pass_t;

struct brj_passes_s {
  const brj_pass_layout_t *l;
  brj_passes_out_t out;
  unsigned planes, bits, page_units, release_at;
  size_t row_bytes;
  phase_t *phases;
  unsigned num_phases;

  // Per page.
  unsigned phase, since; // current phase, rows in it so far
  unsigned pos, row;     // units fed, rows seen
  unsigned head;         // ring index of the next pass to be sent
  unsigned skipped;      // FOLLOW: blank rows since the last pass
  pass_t pass[MAX_PASSES];
  unsigned nozzles[CHUNK_ROWS]; // of the rows in this chunk (16 passes)
  bool failed, released;
  uint8_t *masked, *packed;
};

// --- the pass table ----------------------------------------------------------

static unsigned phase_feed(const brj_pass_layout_t *l, unsigned i) {
  unsigned np = l->passes;
  switch (l->kind) {
  case BRJ_PASS_GROUP:
    return i % np ? 1 : l->start;
  case BRJ_PASS_RAMP:
    // One pass past the table: its rows are placed for a feed of 11 (only
    // the 16-pass mode gets there), but what is sent is 0, see send_pass().
    return i == 0 ? l->start : i < np ? l->in : i < 3 * np ? l->rows
           : i < l->phases ? l->out : 11;
  default:
    return l->rows;
  }
}

static bool build_phases(brj_passes_t *p) {
  const brj_pass_layout_t *l = p->l;
  unsigned np = l->passes, n = l->kind == BRJ_PASS_RAMP ? l->phases
                               : l->kind == BRJ_PASS_GROUP ? np : 1;
  bool ramp = l->kind == BRJ_PASS_RAMP;
  unsigned known = !ramp ? n + np : np == 16 ? n + 1 : n; // positions that matter
  unsigned pos[128], end[128];        // of each pass; its last row
  if (known > sizeof pos / sizeof *pos)
    return false;
  for (unsigned i = 0, at = 0; i < known; i++) {
    pos[i] = at += phase_feed(l, i) * l->unit;
    end[i] = pos[i] + (l->rows - 1u) * PITCH;
  }
  if (ramp) {
    // The last passes of the page close one after another.
    unsigned first = n - np, at = pos[first] + l->tail * PITCH;
    end[first] = at;
    for (unsigned i = first + 1; i < n; i++) {
      at = pos[i] + ((at - pos[i]) / PITCH + 1) * PITCH;
      end[i] = at;
    }
  }
  p->phases = calloc(n, sizeof *p->phases);
  if (!p->phases)
    return false;
  p->num_phases = n;
  unsigned y = l->top;
  for (unsigned i = 0; i < n; i++) {
    phase_t *h = &p->phases[i];
    h->feed = phase_feed(l, i);
    // Pass i is sent once its last row is in. Some rows near the edges are in
    // reach of two passes: at the top the first prints them, at the bottom
    // the last.
    for (unsigned q = i + 1; ramp && i >= 2 * np && i < n - np && q < n; q++)
      if ((pos[q] - pos[i]) % PITCH == 0 && pos[q] <= end[i])
        end[i] = pos[q] - PITCH;
    if (end[i] < y)
      return false;
    h->count = (end[i] - y) / l->unit + 1;
    h->slots = calloc(h->count, sizeof *h->slots);
    if (!h->slots)
      return false;
    for (unsigned r = 0; r < h->count; r++) {
      unsigned at = y + r * l->unit, found = known;
      for (unsigned q = i > np ? i - np : 0; q < known && pos[q] <= at; q++) {
        if ((at - pos[q]) % PITCH || (at - pos[q]) / PITCH >= l->rows ||
            (ramp && q == n && at <= end[n - np]))
          continue;
        if (found == known || found < i || (ramp && found >= 2 * np))
          found = q;
      }
      if (found == known)
        return false;
      h->slots[r] = (slot_t){(uint8_t)((found + np - i) % np),
                             (uint8_t)((at - pos[found]) / PITCH)};
    }
    y = end[i] + l->unit;
  }
  return true;
}

// --- life --------------------------------------------------------------------

brj_passes_t *brj_passes_new(const brj_pass_layout_t *layout, unsigned planes,
                             unsigned bits, size_t row_bytes,
                             unsigned page_units, const brj_passes_out_t *out) {
  if (!layout || !out || !out->write || !row_bytes ||
      (planes != 1 && planes != 4) || (bits != 2 && bits != 4) ||
      (layout->split > 1 && bits != 2))
    return NULL;
  brj_passes_t *p = calloc(1, sizeof *p);
  if (!p)
    return NULL;
  p->l = layout;
  p->out = *out;
  p->planes = planes;
  p->bits = bits;
  p->row_bytes = row_bytes;
  p->page_units = page_units;
  // Whole inches of the page, less 2.1 inches.
  unsigned dots = page_units / 24000 * 300;
  p->release_at = dots < 630 ? 0 : (dots - 630) * 80;
  p->masked = malloc(row_bytes);
  p->packed = malloc(3 + brj_hbp_compress_bound(row_bytes));
  if (!p->masked || !p->packed || !build_phases(p)) {
    brj_passes_free(p);
    return NULL;
  }
  return p;
}

void brj_passes_free(brj_passes_t *p) {
  if (!p)
    return;
  for (unsigned i = 0; i < p->num_phases; i++)
    free(p->phases[i].slots);
  free(p->phases);
  for (unsigned i = 0; i < MAX_PASSES; i++)
    free(p->pass[i].data);
  free(p->masked);
  free(p->packed);
  free(p);
}

unsigned brj_passes_position(const brj_passes_t *p) { return p->pos; }

static void pass_clear(pass_t *b) {
  b->len = 0;
  b->lead = b->count = 0;
}

bool brj_passes_page_begin(brj_passes_t *p) {
  if (!p || p->failed)
    return false;
  p->phase = p->since = p->pos = p->row = p->head = p->skipped = 0;
  p->released = false;
  for (unsigned i = 0; i < MAX_PASSES; i++)
    pass_clear(&p->pass[i]);
  return true;
}

// --- output ------------------------------------------------------------------

static bool put(brj_passes_t *p, const void *buf, size_t len) {
  if (!p->failed && len && !p->out.write(p->out.ctx, buf, len))
    p->failed = true;
  return !p->failed;
}

static bool blank_rows(brj_passes_t *p, unsigned n) {
  static const char z[] = "ZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZ";
  for (; n >= 32; n -= 32)
    if (!put(p, z, 32))
      return false;
  return put(p, z, n);
}

static bool feed(brj_passes_t *p, unsigned units) {
  p->pos += units;
  for (unsigned n = units / MAX_FEED; n; n--)
    if (!put(p, "F\xFF\x7F", 3))
      return false;
  units %= MAX_FEED;
  const uint8_t f[3] = {'F', (uint8_t)units, (uint8_t)(units >> 8)};
  return put(p, f, 3);
}

static bool has_ink(const pass_t *b) {
  for (size_t i = b->len; i-- > 0;)
    if (b->data[i] != 'Z')
      return true;
  return false;
}

static bool send_rows(brj_passes_t *p, const pass_t *b, unsigned lead) {
  unsigned all = p->l->rows * p->planes;
  return put(p, "ivT\x32\x01", 5) && blank_rows(p, b->lead + lead) &&
         put(p, b->data, b->len) && blank_rows(p, all - b->count - lead);
}

static void check_release(brj_passes_t *p) {
  if (p->released || p->pos <= p->release_at)
    return;
  p->released = true;
  if (p->out.release)
    p->out.release(p->out.ctx);
}

// Sends the next pass; one without ink is only its feed.
static bool send_pass(brj_passes_t *p) {
  const brj_pass_layout_t *l = p->l;
  pass_t *b = &p->pass[p->head];
  // Past its table Brother's driver reads a 0.
  unsigned rows = p->phase < p->num_phases ? p->phases[p->phase].feed : 0;
  bool ok = feed(p, (rows + p->skipped) * l->unit);
  if (ok && has_ink(b)) {
    if (p->out.direction)
      ok = put(p, p->out.direction(p->out.ctx, b->count / p->planes) ? "D\xFF" : "D\0", 2);
    ok = ok && send_rows(p, b, 0);
  }
  pass_clear(b);
  p->skipped = p->since = 0;
  p->head = (p->head + 1) % l->passes;
  p->phase++;
  if (l->kind == BRJ_PASS_RAMP) {
    unsigned bottom = 2 * l->passes;
    if (p->page_units < p->pos ||
        (p->page_units - p->pos) / l->unit <= l->near_end) {
      if (p->phase < bottom)
        p->phase = bottom;
    } else if (p->phase >= bottom) {
      p->phase -= l->passes; // the evenly spaced middle repeats
    }
  } else {
    p->phase %= p->num_phases;
  }
  check_release(p);
  return ok;
}

// --- masks -------------------------------------------------------------------

// Best: each input row is printed five times, and in every byte each of its
// four dots by another of them (one of the five prints none there). Which one
// is drawn from noise. Digit k is the dot of the k-th byte in a group of five.
static const char best_order[72][6] = {
    "0123-", "123-0", "23-01", "3-012", "0213-", "213-0", "13-02", "3-021",
    "0312-", "312-0", "2-031", "-0312", "031-2", "31-20", "-2031", "2031-",
    "0-132", "-1320", "1320-", "320-1", "0132-", "132-0", "32-01", "-0132",
    "0231-", "231-0", "31-02", "-0231", "0321-", "321-0", "1-032", "-0321",
    "013-2", "13-20", "3-201", "2013-", "023-1", "23-10", "3-102", "1023-",
    "032-1", "32-10", "-1032", "1032-", "0-231", "-2310", "2310-", "310-2",
    "01-32", "1-320", "-3201", "3201-", "02-31", "2-310", "-3102", "3102-",
    "03-21", "3-210", "2103-", "103-2", "0-321", "-3210", "3210-", "10-32",
    "03-12", "3-120", "1203-", "203-1", "0-312", "-3120", "3120-", "20-31"};

static void mask_best(const brj_passes_t *p, unsigned plane, const uint8_t *in,
                      uint8_t *out) {
  unsigned at = p->since + p->pos / 4, group = at / 5;
  unsigned n = (unsigned)((brj_pass_noise[(group + plane * 256) & 1023] + 255) * 1024 / 511);
  const char *order = best_order[0];
  unsigned k = 0;
  for (size_t x = 0; x < p->row_bytes; x++) {
    if (x % 5 == 0) {
      int v = brj_pass_noise[(~(unsigned)x - group - plane) & 1023];
      k = at % 5 * (unsigned)((v * 2 + 510) / 511 + 2) % 5;
      order = best_order[(brj_pass_noise[n] * 9 + 2295) * 8 / 511];
      n = (n + 1) & 1023;
    }
    out[x] = order[k] == '-' ? 0 : in[x] & (uint8_t)(0xC0 >> 2 * (order[k] - '0'));
    k = (k + 1) % 5;
  }
}

// 16 passes: two of four rows print half of the dots each; within a nozzle's
// reach of the page's top and bottom edge, all four print a quarter.
static uint8_t mask_fine16(const brj_passes_t *p) {
  static const uint8_t half[4] = {0xCC, 0, 0x33, 0}, quarter[4] = {0xC0, 0x0C, 0x03, 0x30};
  const brj_pass_layout_t *l = p->l;
  bool bl = l->kind == BRJ_PASS_RAMP;
  unsigned at = p->since * l->unit + p->pos, sub = p->row % 4;
  unsigned low = (p->page_units - (bl ? 44901 : 40649)) / 20 * 20;
  unsigned high = (p->page_units - (bl ? 7445 : 3193)) / 20 * 20;
  const unsigned *n = &p->nozzles[p->row % CHUNK_ROWS & ~1u];
  bool halves = false;
  if (at < high)
    halves = at < low && ((l->last - n[0]) * PITCH + at < low ||
                          (l->last - n[1]) * PITCH + at < low);
  else
    halves = high <= l->first * PITCH - n[0] * PITCH + at ||
             high <= l->first * PITCH - n[1] * PITCH + at;
  return halves ? half[sub] : quarter[sub];
}

// --- rows --------------------------------------------------------------------

static bool append(pass_t *b, const void *d, size_t n) {
  if (b->len + n > b->cap) {
    size_t cap = 2 * (b->len + n);
    uint8_t *q = realloc(b->data, cap);
    if (!q)
      return false;
    b->data = q;
    b->cap = cap;
  }
  memcpy(b->data + b->len, d, n);
  b->len += n;
  return true;
}

static bool append_blank(pass_t *b, unsigned n) {
  b->count += n;
  if (!b->len) {
    b->lead += n;
    return true;
  }
  for (; n; n--)
    if (!append(b, "Z", 1))
      return false;
  return true;
}

static bool append_row(brj_passes_t *p, pass_t *b, const uint8_t *row) {
  size_t n = brj_hbp_compress_row(row, p->row_bytes, p->packed + 3);
  p->packed[0] = 'G';
  p->packed[1] = (uint8_t)n;
  p->packed[2] = (uint8_t)(n >> 8);
  b->count++;
  return append(b, p->packed, n + 3);
}

static const slot_t *slot(const brj_passes_t *p, unsigned phase, unsigned since) {
  const phase_t *h = &p->phases[phase < p->num_phases ? phase : p->num_phases - 1];
  return &h->slots[since < h->count ? since : h->count - 1];
}

// Brother looks ahead in its pass table without the jumps of send_pass().
unsigned brj_passes_nozzle(const brj_passes_t *p, unsigned ahead) {
  const brj_pass_layout_t *l = p->l;
  if (l->kind == BRJ_PASS_FOLLOW)
    return p->pass[0].count / p->planes + ahead + l->first;
  unsigned phase = p->phase, since = p->since + ahead;
  while (phase < p->num_phases && since >= p->phases[phase].count) {
    since -= p->phases[phase++].count;
    if (l->kind != BRJ_PASS_RAMP)
      phase %= p->num_phases;
  }
  return slot(p, phase, since)->nozzle + l->first;
}

static bool one_row(brj_passes_t *p, const uint8_t *const *planes) {
  const brj_pass_layout_t *l = p->l;
  bool any = planes[0] || planes[1] || planes[2] || planes[3];
  if (l->passes == 16 && p->row % CHUNK_ROWS == 0)
    for (unsigned i = 0; i < CHUNK_ROWS; i++)
      p->nozzles[i] = brj_passes_nozzle(p, i);
  pass_t *b;
  if (l->kind == BRJ_PASS_FOLLOW) {
    b = &p->pass[0];
    if (!any && !b->len) {
      p->skipped++;
      return true;
    }
  } else {
    const slot_t *at = slot(p, p->phase, p->since);
    b = &p->pass[(p->head + at->pass) % l->passes];
    unsigned gap = at->nozzle * p->planes - b->count;
    if (!append_blank(b, gap))
      return false;
  }
  uint8_t mask = l->split == 2 ? ((p->row >> 4 & 1) + p->row) & 1 ? 0x33 : 0xCC
                 : l->split == 4 && any ? mask_fine16(p) : 0xFF;
  for (unsigned i = 0; i < p->planes; i++) {
    const uint8_t *row = planes[i];
    if (!row || !mask) {
      if (!append_blank(b, 1))
        return false;
      continue;
    }
    // A row whose dots all belong to other passes is still sent as a row.
    if (l->split == 5)
      mask_best(p, i, row, p->masked);
    else if (l->split > 1)
      for (size_t x = 0; x < p->row_bytes; x++)
        p->masked[x] = row[x] & mask;
    if (!append_row(p, b, l->split > 1 ? p->masked : row))
      return false;
  }
  return true;
}

static bool is_blank(const uint8_t *row, size_t n) {
  return !row[0] && !memcmp(row, row + 1, n - 1);
}

bool brj_passes_row(brj_passes_t *p, const uint8_t *const *planes) {
  if (!p || p->failed)
    return false;
  const uint8_t *in[4] = {0};
  for (unsigned i = 0; planes && i < p->planes; i++)
    in[i] = planes[i] && !is_blank(planes[i], p->row_bytes) ? planes[i] : NULL;
  for (unsigned s = 0; s < p->l->split; s++) {
    if (!one_row(p, in)) {
      p->failed = true;
      return false;
    }
    p->row++;
    p->since++;
    bool full = p->l->kind == BRJ_PASS_FOLLOW
                    ? p->pass[0].count == p->l->rows * p->planes
                    : p->phase < p->num_phases &&
                          p->since == p->phases[p->phase].count;
    if (full && !send_pass(p))
      return false;
  }
  return true;
}

// Envelopes end with their lowest nozzles: each open pass is sent early by
// the rows it still lacks, and its rows move down by as many nozzles.
static bool end_group(brj_passes_t *p) {
  const brj_pass_layout_t *l = p->l;
  unsigned before = 0;
  for (unsigned i = 0; i < l->passes; i++) {
    pass_t *b = &p->pass[(p->head + i) % l->passes];
    unsigned lacks = l->rows - b->count / p->planes, down = lacks;
    unsigned units = p->phases[(p->phase + i) % p->num_phases].feed * l->unit;
    if (units < lacks * PITCH)
      lacks = 0, down = before;
    if (!feed(p, units - lacks * PITCH))
      return false;
    if (has_ink(b) && !send_rows(p, b, down * p->planes))
      return false;
    pass_clear(b);
    check_release(p);
    before = down;
  }
  return true;
}

bool brj_passes_page_end(brj_passes_t *p) {
  if (!p || p->failed)
    return false;
  if (p->l->kind == BRJ_PASS_GROUP)
    return end_group(p);
  for (unsigned i = 0; i < p->l->passes; i++)
    if (!send_pass(p))
      return false;
  return true;
}
