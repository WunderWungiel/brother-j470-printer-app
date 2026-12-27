// SPDX-License-Identifier: GPL-3.0-or-later
// Test-only HBP decoder: parses a whole job from memory against the grammar
// in docs/protocol/hbp.md §4, strictly. Header-only; include it once per
// test executable.
//
// Accepts both of Brother's drivers. Windows: 2 NULs after the header, a
// body I per band, t once the paper no longer needs holding on every page
// but the last, no form feed on the last copy, s ff + u16 for custom paper.
// Linux: 4610 NULs, one body I, a form feed on every page.
//
// Rejected: bad job framing (anything but NUL×4608 ESC| ESC@ page+ ESC@ and
// end of data), any other header padding, a page without a form feed that is
// not the last, a second t, unknown command bytes (the Windows user name,
// 4Y, included: we never send it), a row before a pass start, a pass
// not preceded by a feed, a G length longer than the remaining bytes, a G
// payload whose literal overruns it, a G row in a form Brother never sends
// (0x00 control, literals after a 31-zero field, a zero literal byte), G
// rows of different decoded widths on one page, and a body I that differs
// from the header I.
#ifndef BRJ_HBP_DECODE_H
#define BRJ_HBP_DECODE_H

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  uint8_t s, media, thickness, R[2], I, P[3], US[4], dup_mode, dup_side;
  bool bidir_off;
  int16_t S[4];
  bool has_duplex;
  unsigned custom_width; // s ff: paper width in 1/90 inch, else 0
} hbpd_header_t;

typedef struct {
  unsigned feed_before; // sum of F since the previous pass (or page start)
  int D;                // per-pass D byte, -1 absent
  unsigned bands_before; // body I bytes sent on the page so far
  unsigned slots;
  uint8_t **rows; // slots entries: a copy of the G payload, NULL = Z
  size_t *row_len;
} hbpd_pass_t;

typedef struct {
  hbpd_header_t h;
  hbpd_pass_t *passes;
  size_t num_passes;
  unsigned feed_total; // sum of every F on the page
  unsigned *feeds;     // every F value on the page, in order
  size_t num_feeds;
  size_t row_bytes; // decoded width of every G row on the page (0: none yet)
  unsigned padding;    // NULs after X: 2 (Windows) or 4610 (Linux)
  unsigned num_bands;  // body I bytes
  bool more_pages;     // t seen
  size_t mark_passes;  // passes sent before t
  unsigned mark_feed;  // feed_total at t
  bool form_feed;
} hbpd_page_t;

typedef struct {
  hbpd_page_t *pages;
  size_t num_pages;
  char error[128];
} hbpd_job_t;

#define HBPD_JOB_NULS 4608
#define HBPD_LINUX_NULS 4610
#define HBPD_WINDOWS_NULS 2

// Decompresses one G payload into out (cap bytes). Returns the number of
// bytes written (trailing zeros are implicit: callers pad to the row
// width), or SIZE_MAX if a literal overruns the payload or the row exceeds
// cap.
static inline size_t hbpd_unpack_row(const uint8_t *payload, size_t len,
                                     uint8_t *out, size_t cap) {
  size_t i = 0, o = 0;
  while (i < len) {
    uint8_t c = payload[i++];
    size_t z = c & 0x1F, lit = c >> 5;
    if (i + lit > len || o + z + lit > cap)
      return SIZE_MAX;
    memset(out + o, 0, z);
    o += z;
    memcpy(out + o, payload + i, lit);
    o += lit;
    i += lit;
  }
  return o;
}

static inline void hbpd_free(hbpd_job_t *j) {
  for (size_t p = 0; p < j->num_pages; p++) {
    hbpd_page_t *pg = &j->pages[p];
    for (size_t q = 0; q < pg->num_passes; q++) {
      for (unsigned s = 0; s < pg->passes[q].slots; s++)
        free(pg->passes[q].rows[s]);
      free(pg->passes[q].rows);
      free(pg->passes[q].row_len);
    }
    free(pg->passes);
    free(pg->feeds);
  }
  free(j->pages);
  j->pages = NULL;
  j->num_pages = 0;
}

// --- internals -------------------------------------------------------------

typedef struct {
  const uint8_t *d;
  size_t n, p;
  hbpd_job_t *j;
} hbpd_cur_t;

static inline bool hbpd_fail_(hbpd_cur_t *c, const char *fmt, ...) {
  if (!c->j->error[0]) {
    char msg[96];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    snprintf(c->j->error, sizeof c->j->error, "@%zu: %s", c->p, msg);
  }
  return false;
}

static inline bool hbpd_have_(hbpd_cur_t *c, size_t k) {
  return c->n - c->p >= k;
}

static inline bool hbpd_lit_(hbpd_cur_t *c, const void *s, size_t k,
                             const char *what) {
  if (!hbpd_have_(c, k) || memcmp(c->d + c->p, s, k) != 0)
    return hbpd_fail_(c, "expected %s", what);
  c->p += k;
  return true;
}

static inline bool hbpd_u8_(hbpd_cur_t *c, uint8_t *v) {
  if (!hbpd_have_(c, 1))
    return hbpd_fail_(c, "truncated");
  *v = c->d[c->p++];
  return true;
}

static inline bool hbpd_u16_(hbpd_cur_t *c, unsigned *v) {
  if (!hbpd_have_(c, 2))
    return hbpd_fail_(c, "truncated");
  *v = (unsigned)c->d[c->p] | ((unsigned)c->d[c->p + 1] << 8);
  c->p += 2;
  return true;
}

static inline bool hbpd_nuls_(hbpd_cur_t *c, size_t k) {
  size_t q = c->p;
  while (q < c->n && c->d[q] == 0)
    q++;
  if (q - c->p != k)
    return hbpd_fail_(c, "expected %zu NULs, got %zu", k, q - c->p);
  c->p = q;
  return true;
}

static inline bool hbpd_padding_(hbpd_cur_t *c, unsigned *k) {
  bool windows = c->n - c->p > HBPD_WINDOWS_NULS &&
                 c->d[c->p + HBPD_WINDOWS_NULS] != 0;
  *k = windows ? HBPD_WINDOWS_NULS : HBPD_LINUX_NULS;
  return hbpd_nuls_(c, *k);
}

static inline void *hbpd_grow_(void *a, size_t *cap, size_t need, size_t el) {
  if (need <= *cap)
    return a;
  size_t nc = *cap ? *cap * 2 : 8;
  while (nc < need)
    nc *= 2;
  void *b = realloc(a, nc * el);
  if (!b)
    abort();
  memset((char *)b + *cap * el, 0, (nc - *cap) * el);
  *cap = nc;
  return b;
}

static const uint8_t hbpd_esc_bar_[] = {0x1B, 0x7C, 0x01, 0x00, 0x0C};
static const uint8_t hbpd_esc_at_[] = {0x1B, 0x40};

static inline bool hbpd_header_(hbpd_cur_t *c, hbpd_header_t *h) {
  uint8_t b, id;
  unsigned v;
  for (;;) {
    if (!hbpd_u8_(c, &b))
      return false;
    switch (b) {
    case 'X':
      return true;
    case 'M':
    case 'T':
    case 'y':
      if (!hbpd_u8_(c, &id))
        return false;
      break;
    case 'D':
      if (!hbpd_u8_(c, &id))
        return false;
      h->bidir_off = id == 0xFF;
      break;
    case 'N':
      if (!hbpd_u8_(c, &id) || !hbpd_u8_(c, &b))
        return false;
      if (id == 4)
        h->thickness = b;
      else if (id == 5)
        h->media = b;
      else
        return hbpd_fail_(c, "unknown N %u", id);
      break;
    case 'P':
      for (int k = 0; k < 3; k++)
        if (!hbpd_u8_(c, &h->P[k]))
          return false;
      break;
    case 's':
      if (!hbpd_u8_(c, &h->s))
        return false;
      if (h->s == 0xFF && !hbpd_u16_(c, &h->custom_width))
        return false;
      break;
    case 'S':
      for (int k = 0; k < 4; k++) {
        if (!hbpd_u16_(c, &v))
          return false;
        h->S[k] = (int16_t)(uint16_t)v;
      }
      break;
    case '2':
      if (!hbpd_u8_(c, &id) || !hbpd_u8_(c, &b))
        return false;
      if (id == 'S')
        h->dup_mode = b;
      else if (id == 'R')
        h->dup_side = b;
      else
        return hbpd_fail_(c, "unknown header 2%c", id);
      h->has_duplex = true;
      break;
    case 'U':
      if (!hbpd_lit_(c, "S", 1, "US") || !hbpd_u16_(c, &v))
        return false;
      if (v != 4)
        return hbpd_fail_(c, "US length %u, expected 4", v);
      for (int k = 0; k < 4; k++)
        if (!hbpd_u8_(c, &h->US[k]))
          return false;
      break;
    case 'Y':
      if (!hbpd_u16_(c, &v))
        return false;
      break;
    default:
      c->p--;
      return hbpd_fail_(c, "unknown header byte 0x%02x", b);
    }
  }
}

// body := I (F+ pass)* F* FF, with I and at most one t between commands; the
// leading I is consumed by the caller. The job's last page may lack the FF.
static inline bool hbpd_body_(hbpd_cur_t *c, hbpd_page_t *pg) {
  size_t pass_cap = 0, slot_cap = 0, feed_cap = 0;
  unsigned feed = 0;
  bool fed = false, in_pass = false;
  int pending_D = -1;
  for (;;) {
    uint8_t b;
    unsigned v;
    if (!hbpd_u8_(c, &b))
      return false;
    if (b == 0x0C || (b == hbpd_esc_at_[0] && c->n - c->p == 1 &&
                      c->d[c->p] == hbpd_esc_at_[1])) {
      pg->form_feed = b == 0x0C;
      if (!pg->form_feed || pending_D >= 0)
        c->p--;
      return pending_D < 0 || hbpd_fail_(c, "D without pass");
    }
    if (pending_D >= 0 && b != 'i') {
      c->p--;
      return hbpd_fail_(c, "D not followed by i");
    }
    switch (b) {
    case 'I':
      if (!hbpd_u8_(c, &b))
        return false;
      if (b != pg->h.I) {
        c->p--;
        return hbpd_fail_(c, "body I 0x%02x differs from header I 0x%02x", b,
                          pg->h.I);
      }
      pg->num_bands++;
      in_pass = false;
      break;
    case 't':
      if (pg->more_pages) {
        c->p--;
        return hbpd_fail_(c, "second t");
      }
      pg->more_pages = true;
      pg->mark_passes = pg->num_passes;
      pg->mark_feed = pg->feed_total;
      in_pass = false;
      break;
    case 'F':
      if (!hbpd_u16_(c, &v))
        return false;
      feed += v;
      pg->feed_total += v;
      pg->feeds = (unsigned *)hbpd_grow_(pg->feeds, &feed_cap,
                                         pg->num_feeds + 1, sizeof *pg->feeds);
      pg->feeds[pg->num_feeds++] = v;
      fed = true;
      in_pass = false;
      break;
    case 'D': {
      uint8_t x;
      if (!fed) {
        c->p--;
        return hbpd_fail_(c, "D before a feed");
      }
      if (!hbpd_u8_(c, &x))
        return false;
      pending_D = x;
      break;
    }
    case 'i': {
      if (!fed) {
        c->p--;
        return hbpd_fail_(c, "pass without a preceding F");
      }
      if (!hbpd_lit_(c, "v", 1, "v after i") || !hbpd_lit_(c, "T", 1, "T") ||
          !hbpd_u16_(c, &v))
        return false;
      pg->passes = (hbpd_pass_t *)hbpd_grow_(pg->passes, &pass_cap,
                                             pg->num_passes + 1,
                                             sizeof *pg->passes);
      hbpd_pass_t *ps = &pg->passes[pg->num_passes++];
      ps->feed_before = feed;
      ps->D = pending_D;
      ps->bands_before = pg->num_bands;
      feed = 0;
      pending_D = -1;
      fed = false;
      in_pass = true;
      slot_cap = 0;
      break;
    }
    case 'G':
    case 'Z': {
      if (!in_pass) {
        c->p--;
        return hbpd_fail_(c, "row before pass start");
      }
      hbpd_pass_t *ps = &pg->passes[pg->num_passes - 1];
      size_t cap0 = slot_cap;
      ps->rows = (uint8_t **)hbpd_grow_(ps->rows, &cap0, ps->slots + 1,
                                        sizeof *ps->rows);
      ps->row_len = (size_t *)hbpd_grow_(ps->row_len, &slot_cap,
                                         ps->slots + 1, sizeof *ps->row_len);
      if (b == 'G') {
        size_t at = c->p - 1;
        if (!hbpd_u16_(c, &v))
          return false;
        if (!hbpd_have_(c, v)) {
          c->p = at;
          return hbpd_fail_(c, "G length %u overruns the stream", v);
        }
        // Validate the row: Brother's form (hbp.md §4.3) and one decoded
        // width per page -- the device does not pad short rows.
        size_t i = 0, w = 0;
        while (i < v) {
          uint8_t cb = c->d[c->p + i];
          size_t lit = cb >> 5;
          if (cb == 0 || ((cb & 0x1F) == 31 && lit)) {
            c->p = at;
            return hbpd_fail_(c, "G control byte 0x%02x Brother never sends", cb);
          }
          for (size_t k = 1; k <= lit && i + k < v; k++)
            if (c->d[c->p + i + k] == 0) {
              c->p = at;
              return hbpd_fail_(c, "G zero literal byte");
            }
          w += (cb & 0x1F) + lit;
          i += 1 + lit;
        }
        if (i != v) {
          c->p = at;
          return hbpd_fail_(c, "G literal overruns its payload");
        }
        if (!pg->row_bytes)
          pg->row_bytes = w;
        else if (w != pg->row_bytes) {
          c->p = at;
          return hbpd_fail_(c, "G row width %zu, page rows are %zu", w, pg->row_bytes);
        }
        ps->rows[ps->slots] = (uint8_t *)malloc(v ? v : 1);
        if (!ps->rows[ps->slots])
          abort();
        memcpy(ps->rows[ps->slots], c->d + c->p, v);
        ps->row_len[ps->slots] = v;
        c->p += v;
      }
      ps->slots++;
      break;
    }
    default:
      c->p--;
      return hbpd_fail_(c, "unknown body byte 0x%02x", b);
    }
  }
}

// Parses a whole job. On failure returns false, frees everything and
// leaves a message in out->error; on success the caller calls hbpd_free.
static inline bool hbpd_parse(const uint8_t *d, size_t n, hbpd_job_t *out) {
  memset(out, 0, sizeof *out);
  hbpd_cur_t c = {d, n, 0, out};
  size_t page_cap = 0;

  if (!hbpd_nuls_(&c, HBPD_JOB_NULS) ||
      !hbpd_lit_(&c, hbpd_esc_bar_, sizeof hbpd_esc_bar_, "job ESC|") ||
      !hbpd_lit_(&c, hbpd_esc_at_, sizeof hbpd_esc_at_, "job ESC@"))
    goto fail;

  for (;;) {
    if (hbpd_have_(&c, 2) && memcmp(d + c.p, hbpd_esc_at_, 2) == 0) {
      if (out->num_pages == 0) {
        hbpd_fail_(&c, "job has no pages");
        goto fail;
      }
      c.p += 2;
      if (c.p != n) {
        hbpd_fail_(&c, "%zu trailing bytes after the final ESC@", n - c.p);
        goto fail;
      }
      return true;
    }
    if (!hbpd_lit_(&c, hbpd_esc_bar_, sizeof hbpd_esc_bar_, "page ESC| or final ESC@"))
      goto fail;
    out->pages = (hbpd_page_t *)hbpd_grow_(out->pages, &page_cap,
                                           out->num_pages + 1,
                                           sizeof *out->pages);
    hbpd_page_t *pg = &out->pages[out->num_pages++];
    uint8_t mode2;
    if (!hbpd_lit_(&c, "R", 1, "R") || !hbpd_u8_(&c, &pg->h.R[0]) ||
        !hbpd_u8_(&c, &pg->h.R[1]) || !hbpd_lit_(&c, "I", 1, "header I") ||
        !hbpd_u8_(&c, &pg->h.I) || !hbpd_header_(&c, &pg->h) ||
        !hbpd_padding_(&c, &pg->padding) ||
        !hbpd_lit_(&c, "I", 1, "body I") || !hbpd_u8_(&c, &mode2))
      goto fail;
    if (mode2 != pg->h.I) {
      c.p--;
      hbpd_fail_(&c, "body I 0x%02x differs from header I 0x%02x", mode2,
                 pg->h.I);
      goto fail;
    }
    pg->num_bands = 1;
    if (!hbpd_body_(&c, pg))
      goto fail;
  }

fail:
  hbpd_free(out);
  return false;
}

#endif
