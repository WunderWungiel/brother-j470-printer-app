// SPDX-License-Identifier: GPL-3.0-or-later
// Brother network scan protocol (TCP 54921), docs/protocol/scan.md.
// Request framing, replies and image chunks (scan.md §2–§4), and the
// user's scan area in mm -> device pixels (scan.md §5). No I/O here.
#ifndef BRJ_SCAN_PROTO_H
#define BRJ_SCAN_PROTO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "model.h"

typedef enum { BRJ_SCAN_COLOR, BRJ_SCAN_GRAY, BRJ_SCAN_LINEART } brj_scan_mode_t;

// Hundredths of mm from the glass's top-left corner. {0,0,0,0}: the whole
// source; any other area needs w > 0 and h > 0.
typedef struct brj_scan_area_s { int x, y, w, h; } brj_scan_area_t;

// Device pixels at the scan dpi, as sent in the X request's A field.
typedef struct brj_scan_px_area_s { int x1, y1, x2, y2; } brj_scan_px_area_t;

// Full-source height in px. Flatbed: lease_h_px clamped to
// [0, ceil(flatbed_max_length·dpi/2540)]. ADF (the lease height is 0):
// floor(adf_max_length·dpi/2540 − origin_y_300·dpi/300).
int brj_scan_max_height_px(const brj_scan_caps_t *c, int dpi, bool adf, int lease_h_px);

// Convert a to device pixels at dpi, clamped to
// [0, round16(max_width)] × [0, max_h_px]. Width is at least 16 px, height at
// least 1 row. false (err set) when the area is negative, has a zero width or
// height (other than {0,0,0,0}), or starts outside the source.
bool brj_scan_area_to_px(const brj_scan_caps_t *c, int dpi, const brj_scan_area_t *a,
                         int max_h_px, brj_scan_px_area_t *out, char *err, size_t errlen);

// What to request and how to lay the image out on the delivered page.
typedef struct brj_scan_layout_s {
  brj_scan_px_area_t a; // the X request's A field
  int width, height;    // the page
  int left, top;        // the image's place on it; the rest is white
  int used;             // columns kept of each row; the device sends a.x2 - a.x1
  bool crop;            // end the page with the last row sent
} brj_scan_layout_t;

// The layout for area a at dpi under c's profile. Compat: brj_scan_area_to_px's
// pixels, as they come. Windows: the driver's own rounding, paper margins and
// row padding (scan.md §9); TWAIN takes no offset. false (err set) for an area
// that cannot be scanned.
bool brj_scan_layout(const brj_scan_caps_t *c, int dpi, brj_scan_mode_t m,
                     const brj_scan_area_t *a, bool adf, int lease_w_px, int lease_h_px,
                     brj_scan_layout_t *out, char *err, size_t errlen);

// Whether a page can be built from l. Checked before a scan starts, so that a
// bad layout never moves paper.
bool brj_scan_layout_valid(const brj_scan_layout_t *l, brj_scan_mode_t m);

// The adjustment the Windows drivers make themselves, after sending the same
// brightness and contrast (0..100) to the device. false: none for this mode.
bool brj_scan_tone_table(brj_scan_profile_t p, brj_scan_mode_t m, int brightness, int contrast,
                         uint8_t out[256]);

#define BRJ_SCAN_PORT 54921

// --- greeting (scan.md §6, §7) ---

typedef enum { BRJ_GREETING_READY, BRJ_GREETING_BUSY, BRJ_GREETING_BAD } brj_scan_greeting_t;

// line without CR/LF: "+OK 200" is READY, "-NG 401" (another connection is
// open) is BUSY, anything else BAD.
brj_scan_greeting_t brj_scan_parse_greeting(const char *line);

// --- requests (scan.md §2) ---
// Each writes one framed request and returns its length, 0 if cap is too small.

size_t brj_scan_req_query(uint8_t *buf, size_t cap);                            // ESC Q
size_t brj_scan_req_lease(uint8_t *buf, size_t cap, int dpi, brj_scan_mode_t m); // ESC I R M
size_t brj_scan_req_adf_probe(uint8_t *buf, size_t cap);                        // ESC D ADF
// ESC X. Colour is C=JPEG with J=MID; Grey and Line-art are C=RLENGTH, no J.
size_t brj_scan_req_start(uint8_t *buf, size_t cap, int dpi, brj_scan_mode_t m,
                          int brightness, int contrast, const brj_scan_px_area_t *a);

// The Windows drivers' requests (scan.md §9). select (WIA only) picks the
// source before the lease; its reply is one status byte.
size_t brj_scan_req_select(uint8_t *buf, size_t cap, bool adf);
size_t brj_scan_req_lease_for(uint8_t *buf, size_t cap, brj_scan_profile_t p, int dpi,
                              brj_scan_mode_t m);
size_t brj_scan_req_start_for(uint8_t *buf, size_t cap, brj_scan_profile_t p, int dpi,
                              brj_scan_mode_t m, int brightness, int contrast,
                              const brj_scan_px_area_t *a, bool adf);

// --- replies (scan.md §3) ---

typedef struct brj_scan_lease_s {
  int status, xdpi, ydpi;
  int adf; // 1 = paper in feeder, 2 = empty
  int width_mm, width_px, height_mm, height_px;
} brj_scan_lease_t;

// I reply: u8 status, u16 LE length, ASCII "xdpi,ydpi,adf,w_mm,w_px,h_mm,h_px,"
// NUL. >0: bytes consumed; 0: need more bytes; -1: malformed.
int brj_scan_parse_lease(const uint8_t *buf, size_t len, brj_scan_lease_t *out);

// The 30-byte Q reply, same convention; malformed unless byte 0 == 0xC1.
int brj_scan_parse_query_reply(const uint8_t *buf, size_t len);

// --- image chunks (scan.md §4) ---

typedef enum {
  BRJ_CHUNK_NEED_MORE,
  BRJ_CHUNK_JPEG,        // 0x64: a slice of the page's JPEG stream
  BRJ_CHUNK_ROW,         // 0x42: one PackBits-coded row
  BRJ_CHUNK_RAW_ROW,     // 0x40: one uncompressed row
  BRJ_CHUNK_PAGE_END,    // 0x82
  BRJ_CHUNK_SESSION_END, // 0x80
  BRJ_CHUNK_UNKNOWN      // anything else, e.g. a 1-byte status such as 0x83 (cancel ack)
} brj_scan_chunk_kind_t;

typedef struct brj_scan_chunk_s {
  brj_scan_chunk_kind_t kind;
  uint8_t id;                // first byte, also for UNKNOWN
  unsigned page;             // header offset 3
  unsigned rows_done;        // header offset 6 (JPEG progress)
  const uint8_t *payload;    // points into buf
  size_t len;
  size_t consumed;           // bytes to drop from buf; 0 for NEED_MORE, 1 for SESSION_END/UNKNOWN
} brj_scan_chunk_t;

// Classify the chunk at the start of buf. A known id whose bytes 1–2 are not
// 07 00, or a data chunk longer than 65524 bytes, is UNKNOWN.
void brj_scan_next_chunk(const uint8_t *buf, size_t len, brj_scan_chunk_t *out);

#endif
