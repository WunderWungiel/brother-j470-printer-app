// Brother network scan protocol (TCP 54921), docs/protocol/scan.md.
// This part: the user's scan area in mm -> device pixels (scan.md §5).
#ifndef BRJ_SCAN_PROTO_H
#define BRJ_SCAN_PROTO_H

#include <stdbool.h>
#include <stddef.h>

#include "model.h"

typedef enum { BRJ_SCAN_COLOR, BRJ_SCAN_GRAY, BRJ_SCAN_LINEART } brj_scan_mode_t;

// Hundredths of mm from the glass's top-left corner. w == 0 && h == 0: the
// whole source.
typedef struct brj_scan_area_s { int x, y, w, h; } brj_scan_area_t;

// Device pixels at the scan dpi, as sent in the X request's A field.
typedef struct brj_scan_px_area_s { int x1, y1, x2, y2; } brj_scan_px_area_t;

// Full-source height in px. Flatbed: lease_h_px. ADF (the lease height is 0):
// floor(adf_max_length·dpi/2540 − origin_y_300·dpi/300).
int brj_scan_max_height_px(const brj_scan_caps_t *c, int dpi, bool adf, int lease_h_px);

// Convert a to device pixels at dpi, clamped to
// [0, round16(max_width)] × [0, max_h_px]. Width is at least 16 px, height at
// least 1 row. false (err set) when the area is negative or starts outside
// the source.
bool brj_scan_area_to_px(const brj_scan_caps_t *c, int dpi, const brj_scan_area_t *a,
                         int max_h_px, brj_scan_px_area_t *out, char *err, size_t errlen);

#endif
