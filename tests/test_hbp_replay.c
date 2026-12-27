// SPDX-License-Identifier: GPL-3.0-or-later
// Feeds the rows of the Windows driver's captures back through our pass
// engine and expects its bytes. The halftoning plays no part here. Skips
// without fixtures/private; WINDOWS_CAPTURES overrides the directory.
// usage: test_hbp_replay [file.prn ... | --shard K N]
#include "hbp_band.h"
#include "hbp_compress.h"
#include "hbp_passes.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  uint8_t *d;
  size_t n, cap;
} buf_t;

static bool put(void *ctx, const void *p, size_t len) {
  buf_t *b = ctx;
  if (b->n + len > b->cap) {
    b->cap = 2 * (b->n + len);
    b->d = realloc(b->d, b->cap);
    if (!b->d)
      abort();
  }
  memcpy(b->d + b->n, p, len);
  b->n += len;
  return true;
}

// Printable lines (600 dpi) by size code: bordered, borderless.
static const unsigned heights[][3] = {
    {0, 6460, 6720}, {1, 6876, 7136}, {2, 8260, 0},    {3, 6160, 0},
    {6, 4372, 0},    {7, 4820, 0},    {10, 4160, 0},   {11, 3356, 3616},
    {12, 4664, 0},   {13, 3464, 0},   {19, 4660, 4920}, {20, 3460, 3720},
    {24, 2860, 3120}, {25, 4060, 4320}};

typedef struct {
  const uint8_t *d;
  size_t n, p;
} cur_t;

static unsigned u16(const uint8_t *d) { return d[0] | (unsigned)d[1] << 8; }

typedef struct {
  brj_mode_t mode;
  unsigned planes, bits, height;
  bool borderless, envelope, interlaced, per_pass, turned;
  int16_t S[4];
} page_t;

// Reads one page header. false: not a page this test replays.
static bool header(cur_t *c, page_t *h) {
  memset(h, 0, sizeof *h);
  unsigned R = 0, size = 999, media = 0, us = 0, side = 0;
  for (;;) {
    const uint8_t *q = c->d + c->p;
    switch (*q) {
    case '4': c->p += strlen((const char *)q) + 1; break;
    case 'R': R = q[1] << 8 | q[2]; c->p += 3; break;
    case 'I':
      h->planes = q[1] & 1 ? 4 : 1, h->bits = q[1] >> 4 == 4 ? 4 : 2;
      c->p += 2;
      break;
    case 'M': case 'D': case 'T': c->p += 2; break;
    case 'N':
      if (q[1] == 4) h->envelope = q[2] == 4;
      else media = q[2];
      c->p += 3;
      break;
    case 'P': c->p += 4; break;
    case 's':
      size = q[1];
      c->p += 2;
      if (size == 0xFF) return false; // custom size: height not in the header
      break;
    case 'S':
      for (int i = 0; i < 4; i++) h->S[i] = (int16_t)u16(q + 1 + 2 * i);
      c->p += 9;
      break;
    case '2': if (q[1] == 'R') side = q[2]; c->p += 3; break;
    case 'y': c->p += 2; break;
    case 'U': us = q[7]; c->p += 8; break;
    case 'Y': c->p += 3; break;
    case 'X': c->p += 3; goto done;
    default: return false;
    }
  }
done:
  h->borderless = h->S[2] < 0;
  h->envelope = size == 6 || size == 10 || size == 12 || size == 13;
  h->interlaced = media != 0 && media != 4;
  h->turned = side == 2 && h->S[0] > h->S[1];
  h->mode = us == 0x52 ? BRJ_MODE_DRAFT : us == 0x51 ? BRJ_MODE_NORMAL
          : R == 0x0303 && !media ? BRJ_MODE_PHOTO : R == 0x0203 ? BRJ_MODE_SMALL
          : BRJ_MODE_FINE;
  for (size_t i = 0; i < sizeof heights / sizeof *heights; i++)
    if (heights[i][0] == size) h->height = heights[i][1 + h->borderless];
  return h->height != 0;
}

typedef struct {
  const uint8_t *d;
  size_t n;
} payload_t;

static bool next_d(void *ctx) { // the capture's own D bytes
  cur_t *c = ctx;
  return c->p < c->n && c->d[c->p++];
}

typedef struct { buf_t out; cur_t dirs; size_t release; } sink_t;
static bool sink_put(void *ctx, const void *p, size_t n) { return put(&((sink_t *)ctx)->out, p, n); }
static bool sink_dir(void *ctx, unsigned rows) { (void)rows; return next_d(&((sink_t *)ctx)->dirs); }
static void sink_release(void *ctx) { ((sink_t *)ctx)->release = ((sink_t *)ctx)->out.n; }

static void unpack(const payload_t *p, uint8_t *out, size_t cap) {
  size_t o = 0;
  for (size_t i = 0; i < p->n;) {
    uint8_t c = p->d[i++];
    o += c & 31;
    for (unsigned k = c >> 5; k && o < cap && i < p->n; k--) out[o++] |= p->d[i++];
  }
}

static size_t width(const payload_t *p) {
  size_t o = 0;
  for (size_t i = 0; i < p->n;) {
    uint8_t c = p->d[i++];
    o += (c & 31u) + (c >> 5);
    i += c >> 5;
  }
  return o;
}

// 0 same, 1 different, 2 not replayed.
static int page(cur_t *c, const char *name, unsigned number, bool last_mode_best) {
  page_t h;
  if (!header(c, &h)) return 2;
  if (last_mode_best) h.mode = BRJ_MODE_BEST;
  const brj_pass_layout_t *L =
      brj_pass_layout(h.mode, h.borderless, h.envelope, h.interlaced);
  if (!L) { printf("%s p%u: no layout\n", name, number); return 1; }
  unsigned units = h.height * 40, rows = units / L->unit;
  payload_t *in = calloc((size_t)rows * h.planes, sizeof *in);
  buf_t want = {0}, dirs = {0};
  unsigned pos = 0, bad = 0;
  size_t rb = 0, bands = 0, release = 0;
  bool end = false;
  while (!end && c->p < c->n) {
    const uint8_t *q = c->d + c->p;
    switch (*q) {
    case 'I': bands++; put(&want, q, 2); c->p += 2; break;
    case 'F': pos += u16(q + 1); put(&want, q, 3); c->p += 3; break;
    case 'D': put(&dirs, q + 1, 1); h.per_pass = true; put(&want, q, 2); c->p += 2; break;
    case 't': release = want.n; c->p++; break;
    case 'i': {
      c->p += 5;
      for (unsigned s = 0; s < L->rows * h.planes; s++) {
        if (c->d[c->p] == 'Z') { c->p++; continue; }
        payload_t row = {c->d + c->p + 3, u16(c->d + c->p + 1)};
        c->p += 3 + row.n;
        if (!rb) rb = width(&row);
        long y = (long)pos + 80 * (long)(s / h.planes) - (long)L->top;
        if (y < 0 || y % L->unit || y / L->unit >= rows) { bad++; continue; }
        in[y / L->unit * h.planes + s % h.planes] = row;
      }
      put(&want, q, (size_t)(c->d + c->p - q));
      break;
    }
    case 0x0C: c->p++; end = true; break;
    case 0x1B: end = true; break;
    default: printf("%s p%u: unknown byte %02x\n", name, number, *q); free(in); return 1;
    }
  }
  sink_t out = {.dirs = {dirs.d, dirs.n, 0}};
  brj_passes_t *p = brj_passes_new(L, h.planes, h.bits, rb ? rb : 1, units,
                                   &(brj_passes_out_t){sink_put, h.per_pass ? sink_dir : NULL, sink_release, &out});
  uint8_t *data = malloc(4 * rb + 4);
  // Page rows per band; a turned page starts with the short band.
  // Ink save works on whole pages.
  unsigned dpi = h.mode == BRJ_MODE_DRAFT ? 300 : 600, lines, bh, nb;
  for (;; dpi = 300) {
    lines = h.height * dpi / 600;
    bh = bands == 1 ? lines : brj_band_height(lines);
    nb = (lines + bh - 1) / bh;
    if (nb == bands || dpi == 300) break;
  }
  if (dpi == 300 && h.mode != BRJ_MODE_DRAFT) { // the dialog never asks for this
    free(in); free(want.d); free(dirs.d);
    return 2;
  }
  unsigned per_line = 24000 / dpi / L->unit, line_rows = 24000 / dpi % L->unit ? 0 : per_line;
  bool ok = p && data && brj_passes_page_begin(p);
  unsigned row = 0;
  uint8_t mark[2] = {'I', (uint8_t)((h.bits == 4 ? 0x40 : 0x30) + (h.planes == 4))};
  for (unsigned b = 0; ok && b < nb; b++) {
    unsigned n = h.turned ? nb - 1 - b : b, len = n == nb - 1 ? lines - n * bh : bh;
    put(&out.out, mark, 2);
    unsigned stop = row + (line_rows ? len * line_rows : len / 2);
    for (; ok && row < stop; row += L->split) {
      const uint8_t *planes[4] = {0};
      memset(data, 0, 4 * rb);
      for (unsigned s = 0; s < L->split; s++)
        for (unsigned i = 0; i < h.planes; i++) {
          payload_t *q = &in[(size_t)(row + s) * h.planes + i];
          if (!q->d) continue;
          unpack(q, data + i * rb, rb);
          planes[i] = data + i * rb;
        }
      ok = brj_passes_row(p, planes);
    }
  }
  ok = ok && brj_passes_page_end(p);
  size_t at = 0;
  while (at < want.n && at < out.out.n && want.d[at] == out.out.d[at]) at++;
  bool same = ok && !bad && at == want.n && at == out.out.n;
  if (!same)
    printf("%s p%u: mode %d rows %u off-grid %u bands %zu/%u: %zu of %zu bytes, first difference at %zu\n",
           name, number, h.mode, rows, bad, bands, nb, out.out.n, want.n, at);
  if (same && release && out.release != release) {
    printf("%s p%u: released at %zu, Windows at %zu\n", name, number, out.release, release);
    same = false;
  }
  brj_passes_free(p);
  free(data); free(in); free(want.d); free(dirs.d); free(out.out.d);
  return same ? 0 : 1;
}

static int file(const char *path, const char *name, unsigned counts[3]) {
  FILE *f = fopen(path, "rb");
  if (!f) return 1;
  fseek(f, 0, SEEK_END);
  size_t n = (size_t)ftell(f);
  rewind(f);
  uint8_t *d = malloc(n + 16);
  if (!d || fread(d, 1, n, f) != n) abort();
  memset(d + n, 0, 16);
  fclose(f);
  int rc = 0;
  cur_t c = {d, n, 4608 + 7};
  // Best and Fine share their header bytes except P's last.
  for (unsigned k = 1; c.p + 5 < n && !memcmp(d + c.p, "\x1b|\x01\0\x0c", 5); k++) {
    c.p += 5;
    const uint8_t *P = d + c.p;
    while (!(P[0] == 'P' && P[1] == 0x80 && P[4] == 'T')) P++;
    const uint8_t *N = d + c.p;
    while (!(N[0] == 'N' && N[1] == 5)) N++;
    bool best = N[2] && (P[2] == 1 || P[3] == 0xD0);
    int r = page(&c, name, k, best);
    counts[r]++;
    rc |= r == 1;
    if (r == 2) break;
  }
  free(d);
  return rc;
}

int main(int argc, char **argv) {
  unsigned counts[3] = {0};
  int rc = 0;
  unsigned shard = 0, shards = 1, seen = 0;
  if (argc == 4 && !strcmp(argv[1], "--shard")) {
    shard = (unsigned)atoi(argv[2]), shards = (unsigned)atoi(argv[3]);
    argc = 1;
  }
  if (argc > 1) {
    for (int i = 1; i < argc; i++) rc |= file(argv[i], argv[i], counts);
  } else {
    const char *root = getenv("WINDOWS_CAPTURES");
    static const char *const suites[] = {"matrix", "review", "audit470", "verify470", "transfer470"};
    for (size_t s = 0; root && s < sizeof suites / sizeof *suites; s++) {
      char dir[512];
      snprintf(dir, sizeof dir, "%s/%s", root, suites[s]);
      DIR *dp = opendir(dir);
      for (struct dirent *e; dp && (e = readdir(dp));) {
        size_t len = strlen(e->d_name);
        if (len < 5 || strcmp(e->d_name + len - 4, ".prn")) continue;
        if (seen++ % shards != shard) continue;
        char path[1024];
        snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
        rc |= file(path, e->d_name, counts);
      }
      if (dp) closedir(dp);
    }
    if (!seen) {
      puts("no captures");
      return 77; // meson: skipped
    }
  }
  printf("%u pages equal, %u different, %u not replayed\n", counts[0], counts[1], counts[2]);
  return rc;
}
