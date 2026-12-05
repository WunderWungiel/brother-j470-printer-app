// Scan area conversion, docs/protocol/scan.md §5 ("Area rule"):
//   o = origin_300·dpi/300 px (dpi/12 on the J470DW)
//   x = round16(mm·dpi/25.4 − o), nearest multiple of 16, ties up
//   y = floor(mm·dpi/25.4 − o)
//   full width = round16(max_width·dpi/25.4)
#include "scan_proto.h"

#include <math.h>
#include <stdio.h>

static int round16(double v) { return (int)floor(v / 16.0 + 0.5) * 16; }

static double mm100_to_px(int mm100, int dpi) { return mm100 * (double)dpi / 2540.0; }

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

int brj_scan_max_height_px(const brj_scan_caps_t *c, int dpi, bool adf, int lease_h_px) {
  if (!adf)
    return lease_h_px;
  return (int)floor(mm100_to_px(c->adf_max_length, dpi) - c->origin_y_300 * (double)dpi / 300.0);
}

bool brj_scan_area_to_px(const brj_scan_caps_t *c, int dpi, const brj_scan_area_t *a,
                         int max_h_px, brj_scan_px_area_t *out, char *err, size_t errlen) {
  if (a->x < 0 || a->y < 0 || a->w < 0 || a->h < 0) {
    snprintf(err, errlen, "scan area %d,%d %dx%d is negative", a->x, a->y, a->w, a->h);
    return false;
  }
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
    snprintf(err, errlen, "scan area %d,%d %dx%d starts outside the source", a->x, a->y,
             a->w, a->h);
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
