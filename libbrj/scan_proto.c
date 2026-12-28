// SPDX-License-Identifier: GPL-3.0-or-later
// Scan area conversion, docs/protocol/scan.md §5 ("Area rule"):
//   o = origin_300·dpi/300 px (dpi/12 on the J470DW)
//   x = round16(mm·dpi/25.4 − o), nearest multiple of 16, ties up
//   y = floor(mm·dpi/25.4 − o)
//   full width = round16(max_width·dpi/25.4)
#include "scan_proto.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static int round16(double v) { return (int)floor(v / 16.0 + 0.5) * 16; }

static double mm100_to_px(int mm100, int dpi) { return mm100 * (double)dpi / 2540.0; }

// Hundredths of mm as the user typed them: "20", "20.5", "20.25".
static const char *mm_str(char *buf, size_t cap, int mm100) {
  int a = mm100 < 0 ? -mm100 : mm100;
  const char *sign = mm100 < 0 ? "-" : "";
  if (a % 100 == 0)
    snprintf(buf, cap, "%s%d", sign, a / 100);
  else if (a % 10 == 0)
    snprintf(buf, cap, "%s%d.%d", sign, a / 100, a % 100 / 10);
  else
    snprintf(buf, cap, "%s%d.%02d", sign, a / 100, a % 100);
  return buf;
}

// "X,Y mm WxH mm" for error messages.
static void area_msg(char *err, size_t errlen, const brj_scan_area_t *a, const char *what) {
  char x[16], y[16], w[16], h[16];
  snprintf(err, errlen, "scan area %s,%s mm %sx%s mm %s", mm_str(x, sizeof x, a->x),
           mm_str(y, sizeof y, a->y), mm_str(w, sizeof w, a->w), mm_str(h, sizeof h, a->h),
           what);
}

static bool area_shape_ok(const brj_scan_area_t *a, char *err, size_t errlen) {
  if (a->x < 0 || a->y < 0 || a->w < 0 || a->h < 0) {
    area_msg(err, errlen, a, "is negative");
    return false;
  }
  if ((a->w == 0) != (a->h == 0) || (a->w == 0 && (a->x != 0 || a->y != 0))) {
    area_msg(err, errlen, a, "has no width or height");
    return false;
  }
  return true;
}

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

int brj_scan_max_height_px(const brj_scan_caps_t *c, int dpi, bool adf, int lease_h_px) {
  if (!adf) {
    // The lease is the device's word; keep it within the glass.
    int glass = (int)ceil(mm100_to_px(c->flatbed_max_length, dpi));
    return lease_h_px < 0 ? 0 : lease_h_px > glass ? glass : lease_h_px;
  }
  return (int)floor(mm100_to_px(c->adf_max_length, dpi) - c->origin_y_300 * (double)dpi / 300.0);
}

bool brj_scan_area_to_px(const brj_scan_caps_t *c, int dpi, const brj_scan_area_t *a,
                         int max_h_px, brj_scan_px_area_t *out, char *err, size_t errlen) {
  if (!area_shape_ok(a, err, errlen))
    return false;
  int max_w = round16(mm100_to_px(c->max_width, dpi));
  if (a->w == 0 && a->h == 0) {
    *out = (brj_scan_px_area_t){0, 0, max_w, max_h_px};
    return true;
  }
  double ox = c->origin_x_300 * (double)dpi / 300.0;
  double oy = c->origin_y_300 * (double)dpi / 300.0;
  int x1 = clampi(round16(mm100_to_px(a->x, dpi) - ox), 0, max_w);
  int x2 = clampi(round16(mm100_to_px(a->x + a->w, dpi) - ox), 0, max_w);
  int y1 = clampi((int)floor(mm100_to_px(a->y, dpi) - oy), 0, max_h_px);
  int y2 = clampi((int)floor(mm100_to_px(a->y + a->h, dpi) - oy), 0, max_h_px);
  if (x1 >= max_w || y1 >= max_h_px) {
    area_msg(err, errlen, a, "starts outside the source");
    return false;
  }
  // x1 and max_w are multiples of 16 and x1 < max_w, so x1 + 16 fits.
  if (x2 - x1 < 16)
    x2 = x1 + 16;
  if (y2 <= y1)
    y2 = y1 + 1;
  *out = (brj_scan_px_area_t){x1, y1, x2, y2};
  return true;
}

// --- the Windows drivers' layout (scan.md §9) ---
// All divisions truncate, as theirs do. Lengths are 1/1000 in unless named px.

static int up16(int v) { return (v + 15) / 16 * 16; }
static int mil_to_px(int mil, int dpi) { return mil * dpi / 1000; }
static int mil_to_px_near(int mil, int dpi) { return (mil * dpi + 500) / 1000; }
static int mm100_near(int mm100, int per_inch) {
  return (int)floor(mm100_to_px(mm100, per_inch) + 0.5);
}

// One axis of the paper: pos and len of the wanted area, the margin before the
// scannable part and its length.
typedef struct { int lead, start, trail; } wia_axis_t;

static wia_axis_t wia_axis(int pos, int len, int margin, int area) {
  wia_axis_t r = {pos < margin ? margin - pos : 0, pos < margin ? 0 : pos - margin, 0};
  int use = len - r.lead;
  if (r.lead < 1 && r.start + len > area)
    use = area - r.start;
  use = clampi(use, 0, area);
  r.trail = len - use - r.lead > 0 ? len - use - r.lead : 0;
  return r;
}

static bool wia_layout(const brj_scan_win_t *w, int dpi, brj_scan_mode_t m,
                       const brj_scan_area_t *a, bool adf, int lease_w, brj_scan_layout_t *o,
                       char *err, size_t errlen) {
  int doc_len = adf ? w->feeder_length : w->glass_length;
  int area_len = adf ? w->feeder_area_length : w->glass_area_length;
  int doc_w = mil_to_px(w->doc_width, dpi), doc_h = mil_to_px(doc_len, dpi);
  int x = mm100_near(a->x, dpi), y = mm100_near(a->y, dpi);
  int pw = a->w ? mm100_near(a->w, dpi) : doc_w, ph = a->h ? mm100_near(a->h, dpi) : doc_h;
  if (x >= doc_w || y >= doc_h) {
    area_msg(err, errlen, a, "starts outside the source");
    return false;
  }
  if (pw > doc_w - x)
    pw = doc_w - x;
  if (ph > doc_h - y)
    ph = doc_h - y;

  int margin_x = (w->doc_width - w->area_width) / 2, margin_y = (doc_len - area_len) / 2;
  int x_mil = x * 1000 / dpi;
  wia_axis_t h = wia_axis(x_mil, pw * 1000 / dpi, margin_x, w->area_width);
  wia_axis_t v = wia_axis(y * 1000 / dpi, ph * 1000 / dpi, margin_y, area_len);
  if (adf) { // the feeder path keeps fixed side margins and does not shift for them
    h = (wia_axis_t){margin_x, x_mil, margin_x};
    v.trail = v.lead;
  }
  int left = mil_to_px(h.lead, dpi), top = mil_to_px(v.lead, dpi);
  int cols = pw - left - mil_to_px(h.trail, dpi), rows = ph - top - mil_to_px(v.trail, dpi);
  int x1 = mil_to_px(h.start, dpi), y1 = mil_to_px(v.start, dpi);
  // Rows come in multiples of 16 px that must end within the lease's width.
  int full = up16(cols > 0 ? cols : 0), ext = full, over = x1 + full - up16(lease_w);
  if (over > 0)
    ext -= up16(over);
  if (cols < 1 || rows < 1 || ext < 1) {
    area_msg(err, errlen, a, "lies in the margin the scanner can't reach");
    return false;
  }
  int used = ext < full ? ext : cols;
  if (x1 + ext > lease_w && used > lease_w - x1)
    used = lease_w - x1;
  if (m == BRJ_SCAN_LINEART)
    left = (left + 7) / 8 * 8;
  if (used > pw - left)
    used = pw - left;
  if (used < 1) {
    area_msg(err, errlen, a, "lies in the margin the scanner can't reach");
    return false;
  }
  *o = (brj_scan_layout_t){.a = {x1, y1, x1 + ext, y1 + rows}, .width = pw, .height = ph,
                           .left = left, .top = top, .used = used};
  return true;
}

// TWAIN's frame loses 0.08 in each way and its position. The feeder centres it.
static bool twain_layout(const brj_scan_win_t *w, const brj_scan_caps_t *c, int dpi,
                         const brj_scan_area_t *a, bool adf, brj_scan_layout_t *o, char *err,
                         size_t errlen) {
  if (a->x || a->y) {
    area_msg(err, errlen, a, "has an offset, which the TWAIN profile can't scan");
    return false;
  }
  int fw = mm100_near(a->w ? a->w : c->max_width, 1000);
  int fh = a->h ? mm100_near(a->h, 1000) : adf ? w->feeder_length : w->glass_length - 1;
  int area_len = adf ? w->feeder_area_length : w->glass_area_length;
  int width = clampi(fw - 80, 0, w->area_width), height = clampi(fh - 80, 0, area_len);
  int start = adf ? (w->area_width - width) / 2 : 0;
  int max_w = mil_to_px(w->area_width, dpi);
  int x1 = mil_to_px_near(start, dpi);
  int cols = clampi(mil_to_px_near(width, dpi), 0, max_w), rows = mil_to_px_near(height, dpi);
  int span = clampi(mil_to_px_near(start + width, dpi) - x1, 0, max_w);
  if (cols < 1 || rows < 1 || span < 1) {
    area_msg(err, errlen, a, "is too small");
    return false;
  }
  // Rounding the centred frame's edges can ask for one column fewer than the
  // page has. No capture shows what Windows puts there; we leave it white.
  int sent = up16(span);
  *o = (brj_scan_layout_t){.a = {x1, 0, x1 + sent, rows}, .width = cols, .height = rows,
                           .used = cols < sent ? cols : sent};
  return true;
}

bool brj_scan_layout(const brj_scan_caps_t *c, int dpi, brj_scan_mode_t m,
                     const brj_scan_area_t *a, bool adf, int lease_w_px, int lease_h_px,
                     brj_scan_layout_t *out, char *err, size_t errlen) {
  if (c->profile == BRJ_SCAN_PROFILE_COMPAT) {
    brj_scan_px_area_t px;
    if (!brj_scan_area_to_px(c, dpi, a, brj_scan_max_height_px(c, dpi, adf, lease_h_px), &px,
                             err, errlen))
      return false;
    int w = px.x2 - px.x1;
    *out = (brj_scan_layout_t){.a = px, .width = w, .height = px.y2 - px.y1, .used = w,
                               .crop = adf};
    return true;
  }
  if (!area_shape_ok(a, err, errlen))
    return false;
  if (c->profile == BRJ_SCAN_PROFILE_WIA)
    return wia_layout(&c->win, dpi, m, a, adf, lease_w_px, out, err, errlen);
  return twain_layout(&c->win, c, dpi, a, adf, out, err, errlen);
}

bool brj_scan_layout_valid(const brj_scan_layout_t *l, brj_scan_mode_t m) {
  const brj_scan_px_area_t *a = &l->a;
  return a->x1 >= 0 && a->y1 >= 0 && a->x2 > a->x1 && a->y2 > a->y1 && l->width >= 1 &&
         l->height >= 1 && l->left >= 0 && l->top >= 0 && l->used >= 1 &&
         l->used <= a->x2 - a->x1 && l->used <= l->width - l->left &&
         (m != BRJ_SCAN_LINEART || l->left % 8 == 0);
}

bool brj_scan_tone_table(brj_scan_profile_t p, brj_scan_mode_t m, int brightness, int contrast,
                         uint8_t out[256]) {
  bool adjusts = m != BRJ_SCAN_LINEART &&
                 (p == BRJ_SCAN_PROFILE_WIA || (p == BRJ_SCAN_PROFILE_TWAIN && m == BRJ_SCAN_GRAY));
  int b = brightness - 50, c = contrast - 50;
  if (!adjusts || (b == 0 && c == 0))
    return false;
  for (int v = 0; v < 256; v++) {
    int d = v - 128;
    int t = c > 0 ? d * 255 / (255 - 4 * c) : d * (255 + 4 * c) / 255;
    out[v] = (uint8_t)clampi(t + 128 + 2 * b, 0, 255);
  }
  return true;
}

// --- greeting ---

brj_scan_greeting_t brj_scan_parse_greeting(const char *line) {
  if (!line)
    return BRJ_GREETING_BAD;
  if (strncmp(line, "+OK 200", 7) == 0)
    return BRJ_GREETING_READY;
  if (strncmp(line, "-NG 401", 7) == 0)
    return BRJ_GREETING_BUSY;
  return BRJ_GREETING_BAD;
}

// --- requests ---

// Frame "ESC <body> 0x80" into buf; body holds the type letter and LF-ended
// fields. Returns the length, 0 if it does not fit.
static size_t frame(uint8_t *buf, size_t cap, const char *body, int body_len) {
  if (body_len < 0 || (size_t)body_len + 2 > cap)
    return 0;
  buf[0] = 0x1b;
  memcpy(buf + 1, body, (size_t)body_len);
  buf[body_len + 1] = 0x80;
  return (size_t)body_len + 2;
}

static const char *mode_code(brj_scan_mode_t m) {
  switch (m) {
  case BRJ_SCAN_COLOR: return "CGRAY";
  case BRJ_SCAN_GRAY: return "GRAY64";
  default: return "TEXT";
  }
}

size_t brj_scan_req_query(uint8_t *buf, size_t cap) { return frame(buf, cap, "Q\n", 2); }

size_t brj_scan_req_adf_probe(uint8_t *buf, size_t cap) {
  return frame(buf, cap, "D\nADF\n", 6);
}

size_t brj_scan_req_lease(uint8_t *buf, size_t cap, int dpi, brj_scan_mode_t m) {
  char body[64];
  int n = snprintf(body, sizeof body, "I\nR=%d,%d\nM=%s\n", dpi, dpi, mode_code(m));
  return n < (int)sizeof body ? frame(buf, cap, body, n) : 0;
}

size_t brj_scan_req_start(uint8_t *buf, size_t cap, int dpi, brj_scan_mode_t m,
                          int brightness, int contrast, const brj_scan_px_area_t *a) {
  char body[256];
  bool jpeg = m == BRJ_SCAN_COLOR;
  int n = snprintf(body, sizeof body,
                   "X\nR=%d,%d\nM=%s\nC=%s\n%sB=%d\nN=%d\nA=%d,%d,%d,%d\n"
                   "S=NORMAL_SCAN\nP=0\nG=0\nL=0\n",
                   dpi, dpi, mode_code(m), jpeg ? "JPEG" : "RLENGTH", jpeg ? "J=MID\n" : "",
                   brightness, contrast, a->x1, a->y1, a->x2, a->y2);
  return n < (int)sizeof body ? frame(buf, cap, body, n) : 0;
}

size_t brj_scan_req_select(uint8_t *buf, size_t cap, bool adf) {
  return adf ? frame(buf, cap, "S\nADF\n", 6) : frame(buf, cap, "S\nFB\n", 5);
}

size_t brj_scan_req_lease_for(uint8_t *buf, size_t cap, brj_scan_profile_t p, int dpi,
                              brj_scan_mode_t m) {
  if (p == BRJ_SCAN_PROFILE_COMPAT)
    return brj_scan_req_lease(buf, cap, dpi, m);
  char body[64];
  int n = snprintf(body, sizeof body, "I\nR=%d,%d\nM=%s\n%s\n", dpi, dpi, mode_code(m),
                   p == BRJ_SCAN_PROFILE_TWAIN ? "D=SIN" : "");
  return n < (int)sizeof body ? frame(buf, cap, body, n) : 0;
}

size_t brj_scan_req_start_for(uint8_t *buf, size_t cap, brj_scan_profile_t p, int dpi,
                              brj_scan_mode_t m, int brightness, int contrast,
                              const brj_scan_px_area_t *a, bool adf) {
  if (p == BRJ_SCAN_PROFILE_COMPAT)
    return brj_scan_req_start(buf, cap, dpi, m, brightness, contrast, a);
  bool wia = p == BRJ_SCAN_PROFILE_WIA;
  const char *coding = m != BRJ_SCAN_COLOR ? "RLENGTH" : wia ? "JPEG\nJ=MID" : "JPEG\nJ=MIN";
  char body[256];
  int n = snprintf(body, sizeof body, "X\nR=%d,%d\nM=%s\nC=%s\nB=%d\nN=%d\n%sA=%d,%d,%d,%d\n%s",
                   dpi, dpi, mode_code(m), coding, brightness, contrast, wia ? "U=OFF\n" : "",
                   a->x1, a->y1, a->x2, a->y2, !wia ? "D=SIN\nG=0\n" : adf ? "" : "P=1\n");
  return n < (int)sizeof body ? frame(buf, cap, body, n) : 0;
}

// --- replies ---

int brj_scan_parse_lease(const uint8_t *buf, size_t len, brj_scan_lease_t *out) {
  if (len < 3)
    return 0;
  size_t n = (size_t)buf[1] | (size_t)buf[2] << 8;
  if (len < 3 + n)
    return 0;
  int v[7], nv = 0;
  const uint8_t *p = buf + 3, *end = buf + 3 + n;
  while (p < end && *p != 0) {
    if (nv == 7 || *p < '0' || *p > '9')
      return -1;
    long x = 0;
    while (p < end && *p >= '0' && *p <= '9') {
      x = x * 10 + (*p++ - '0');
      if (x > 1000000)
        return -1;
    }
    if (p == end || *p != ',')
      return -1;
    p++;
    v[nv++] = (int)x;
  }
  if (nv != 7)
    return -1;
  *out = (brj_scan_lease_t){buf[0], v[0], v[1], v[2], v[3], v[4], v[5], v[6]};
  return (int)(3 + n);
}

int brj_scan_parse_query_reply(const uint8_t *buf, size_t len) {
  if (len < 1)
    return 0;
  if (buf[0] != 0xc1)
    return -1;
  if (len < 3)
    return 0;
  size_t n = 2 + (size_t)buf[2]; // byte 2 counts the bytes after the 2-byte prefix
  return len < n ? 0 : (int)n;
}

// --- image chunks ---

#define CHUNK_MAX_PAYLOAD 65524

static unsigned u16le(const uint8_t *p) { return (unsigned)p[0] | (unsigned)p[1] << 8; }

void brj_scan_next_chunk(const uint8_t *buf, size_t len, brj_scan_chunk_t *out) {
  *out = (brj_scan_chunk_t){.kind = BRJ_CHUNK_NEED_MORE};
  if (len < 1)
    return;
  uint8_t id = buf[0];
  out->id = id;
  brj_scan_chunk_kind_t kind;
  switch (id) {
  case 0x64: kind = BRJ_CHUNK_JPEG; break;
  case 0x42: kind = BRJ_CHUNK_ROW; break;
  case 0x40: kind = BRJ_CHUNK_RAW_ROW; break;
  case 0x82: kind = BRJ_CHUNK_PAGE_END; break;
  case 0x80:
    out->kind = BRJ_CHUNK_SESSION_END;
    out->consumed = 1;
    return;
  default:
    out->kind = BRJ_CHUNK_UNKNOWN;
    out->consumed = 1;
    return;
  }
  if (len < 3)
    return;
  if (buf[1] != 0x07 || buf[2] != 0x00) {
    out->kind = BRJ_CHUNK_UNKNOWN;
    out->consumed = 1;
    return;
  }
  size_t hdr = kind == BRJ_CHUNK_PAGE_END ? 10 : 12;
  if (len < hdr)
    return;
  size_t plen = hdr == 12 ? u16le(buf + 10) : 0;
  if (plen > CHUNK_MAX_PAYLOAD) {
    out->kind = BRJ_CHUNK_UNKNOWN;
    out->consumed = 1;
    return;
  }
  if (len < hdr + plen)
    return;
  out->kind = kind;
  out->page = u16le(buf + 3);
  out->rows_done = u16le(buf + 6);
  out->payload = hdr == 12 ? buf + 12 : NULL;
  out->len = plen;
  out->consumed = hdr + plen;
}
