// SPDX-License-Identifier: GPL-3.0-or-later
// Scan area conversion: mm -> device pixels, against docs/protocol/scan.md §5.
#include <stdint.h>
#include <string.h>

#include "brj.h"
#include "test.h"

static const brj_scan_caps_t *caps(void) { return brj_model_j470dw()->scan; }

static bool conv(int dpi, brj_scan_area_t a, int max_h, brj_scan_px_area_t *o) {
  char err[128] = "";
  return brj_scan_area_to_px(caps(), dpi, &a, max_h, o, err, sizeof err);
}

TEST(area_table) {
  // Every A value brscan4 sent in the captures (scan.md §5), with the
  // flatbed lease heights of each dpi.
  static const struct {
    int dpi, max_h;
    brj_scan_area_t a;
    int x1, y1, x2, y2;
  } t[] = {
      {100, 1161, {0, 0, 0, 0}, 0, 0, 832, 1161},
      {300, 3484, {0, 0, 0, 0}, 0, 0, 2480, 3484},
      {600, 6968, {0, 0, 0, 0}, 0, 0, 4960, 6968},
      {100, 1161, {2000, 2000, 5000, 5000}, 64, 70, 272, 267},
      {150, 1742, {2000, 2000, 5000, 5000}, 112, 105, 400, 400},
      {200, 2322, {2000, 2000, 5000, 5000}, 144, 140, 528, 534},
      {300, 3484, {2000, 2000, 5000, 5000}, 208, 211, 800, 801},
      {400, 4645, {2000, 2000, 5000, 5000}, 288, 281, 1072, 1069},
      {600, 6968, {2000, 2000, 5000, 5000}, 416, 422, 1600, 1603},
  };
  for (size_t i = 0; i < sizeof t / sizeof t[0]; i++) {
    brj_scan_px_area_t o;
    ASSERT_TRUE(conv(t[i].dpi, t[i].a, t[i].max_h, &o));
    ASSERT_EQ_INT(o.x1, t[i].x1);
    ASSERT_EQ_INT(o.y1, t[i].y1);
    ASSERT_EQ_INT(o.x2, t[i].x2);
    ASSERT_EQ_INT(o.y2, t[i].y2);
  }
}

TEST(area_adf_full) {
  int h = brj_scan_max_height_px(caps(), 300, true, 0);
  ASSERT_EQ_INT(h, 4175);
  ASSERT_EQ_INT(brj_scan_max_height_px(caps(), 300, false, 3484), 3484);
  brj_scan_px_area_t o;
  ASSERT_TRUE(conv(300, (brj_scan_area_t){0, 0, 0, 0}, h, &o));
  ASSERT_EQ_INT(o.x1, 0);
  ASSERT_EQ_INT(o.y1, 0);
  ASSERT_EQ_INT(o.x2, 2480);
  ASSERT_EQ_INT(o.y2, 4175);
}

TEST(area_clamp_right_bottom) {
  brj_scan_px_area_t o;
  ASSERT_TRUE(conv(300, (brj_scan_area_t){20000, 28000, 5000, 5000}, 3484, &o));
  ASSERT_EQ_INT(o.x2, 2480);
  ASSERT_EQ_INT(o.y2, 3484);
}

TEST(area_origin_clamped) {
  brj_scan_px_area_t o;
  ASSERT_TRUE(conv(300, (brj_scan_area_t){0, 0, 5000, 5000}, 3484, &o));
  ASSERT_EQ_INT(o.x1, 0);
  ASSERT_EQ_INT(o.y1, 0);
}

TEST(area_tiny_min16) {
  brj_scan_px_area_t o;
  ASSERT_TRUE(conv(300, (brj_scan_area_t){2000, 2000, 10, 10}, 3484, &o));
  ASSERT_EQ_INT(o.x2 - o.x1, 16);
  ASSERT_TRUE(o.y2 - o.y1 >= 1);
}

TEST(area_tiny_at_right_edge) {
  // a tiny area at the far right still gets 16 px, inside the full width
  brj_scan_px_area_t o;
  ASSERT_TRUE(conv(300, (brj_scan_area_t){21000, 2000, 10, 10}, 3484, &o));
  ASSERT_EQ_INT(o.x2 - o.x1, 16);
  ASSERT_TRUE(o.x2 <= 2480);
}

TEST(area_empty_rejected) {
  static const brj_scan_area_t bad[] = {
      {-100, 0, 5000, 5000}, {30000, 0, 5000, 5000}, {0, 40000, 5000, 5000}};
  for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
    char err[128] = "";
    brj_scan_px_area_t o;
    ASSERT_TRUE(!brj_scan_area_to_px(caps(), 300, &bad[i], 3484, &o, err, sizeof err));
    ASSERT_TRUE(err[0] != '\0');
  }
}

// A zero width or height is a mistake, not "widen to 16 px" or "whole page";
// 0,0,0,0 alone means the whole source.
TEST(area_zero_extent_rejected) {
  static const brj_scan_area_t bad[] = {
      {2000, 2000, 0, 5000}, {2000, 2000, 5000, 0}, {1000, 1000, 0, 0}, {0, 1000, 0, 0}};
  for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
    char err[128] = "";
    brj_scan_px_area_t o;
    ASSERT_TRUE(!brj_scan_area_to_px(caps(), 300, &bad[i], 3484, &o, err, sizeof err));
    ASSERT_TRUE(err[0] != '\0');
  }
  brj_scan_area_t whole = {0, 0, 0, 0};
  char err[128] = "";
  brj_scan_px_area_t o;
  ASSERT_TRUE(brj_scan_area_to_px(caps(), 300, &whole, 3484, &o, err, sizeof err));
  ASSERT_EQ_INT(o.x2, 2480);
  ASSERT_EQ_INT(o.y2, 3484);
}

// The flatbed height comes from the device: clamp it to the glass, and give 0
// for a lease without one (the session refuses it).
TEST(max_height_flatbed_bounded) {
  ASSERT_EQ_INT(brj_scan_max_height_px(caps(), 300, false, 3484), 3484);
  ASSERT_EQ_INT(brj_scan_max_height_px(caps(), 300, false, 1000000), 3485); // ceil(295 mm)
  ASSERT_EQ_INT(brj_scan_max_height_px(caps(), 600, false, 6968), 6968);
  ASSERT_EQ_INT(brj_scan_max_height_px(caps(), 300, false, 0), 0);
  ASSERT_EQ_INT(brj_scan_max_height_px(caps(), 300, false, -5), 0);
}

// Area errors speak the user's unit (mm), not hundredths.
TEST(area_error_in_mm) {
  brj_scan_area_t a = {30000, 0, 5000, 5000};
  char err[128] = "";
  brj_scan_px_area_t o;
  ASSERT_TRUE(!brj_scan_area_to_px(caps(), 300, &a, 3484, &o, err, sizeof err));
  ASSERT_TRUE(strstr(err, "300,0 mm") != NULL);
  ASSERT_TRUE(strstr(err, "50x50 mm") != NULL);
  brj_scan_area_t b = {2050, 1000, 0, 5000};
  ASSERT_TRUE(!brj_scan_area_to_px(caps(), 300, &b, 3484, &o, err, sizeof err));
  ASSERT_TRUE(strstr(err, "20.5,10 mm") != NULL);
}

// --- requests (scan.md §2) ---

#define ASSERT_BYTES(buf, n, lit)                                          \
  do {                                                                     \
    ASSERT_EQ_INT(n, sizeof(lit) - 1);                                     \
    ASSERT_TRUE(memcmp(buf, lit, sizeof(lit) - 1) == 0);                   \
  } while (0)

TEST(req_start_grey_bytes) {
  uint8_t b[256];
  brj_scan_px_area_t a = {208, 211, 800, 801};
  size_t n = brj_scan_req_start(b, sizeof b, 300, BRJ_SCAN_GRAY, 50, 50, &a);
  ASSERT_BYTES(b, n,
               "\x1bX\nR=300,300\nM=GRAY64\nC=RLENGTH\nB=50\nN=50\nA=208,211,800,801\n"
               "S=NORMAL_SCAN\nP=0\nG=0\nL=0\n\x80");
}

TEST(req_start_colour_bytes) {
  uint8_t b[256];
  brj_scan_px_area_t a = {0, 0, 2480, 4175};
  size_t n = brj_scan_req_start(b, sizeof b, 300, BRJ_SCAN_COLOR, 50, 50, &a);
  ASSERT_BYTES(b, n,
               "\x1bX\nR=300,300\nM=CGRAY\nC=JPEG\nJ=MID\nB=50\nN=50\nA=0,0,2480,4175\n"
               "S=NORMAL_SCAN\nP=0\nG=0\nL=0\n\x80");
}

TEST(req_start_lineart_mode) {
  uint8_t b[256];
  brj_scan_px_area_t a = {0, 0, 832, 1161};
  size_t n = brj_scan_req_start(b, sizeof b, 100, BRJ_SCAN_LINEART, 40, 60, &a);
  ASSERT_BYTES(b, n,
               "\x1bX\nR=100,100\nM=TEXT\nC=RLENGTH\nB=40\nN=60\nA=0,0,832,1161\n"
               "S=NORMAL_SCAN\nP=0\nG=0\nL=0\n\x80");
}

TEST(req_lease_bytes) {
  uint8_t b[64];
  size_t n = brj_scan_req_lease(b, sizeof b, 300, BRJ_SCAN_COLOR);
  ASSERT_BYTES(b, n, "\x1bI\nR=300,300\nM=CGRAY\n\x80");
}

TEST(req_query_bytes) {
  uint8_t b[16];
  size_t n = brj_scan_req_query(b, sizeof b);
  ASSERT_BYTES(b, n, "\x1bQ\n\x80");
}

TEST(req_adf_probe_bytes) {
  uint8_t b[16];
  size_t n = brj_scan_req_adf_probe(b, sizeof b);
  ASSERT_BYTES(b, n, "\x1b" "D\nADF\n\x80");
}

TEST(req_cap_too_small) {
  uint8_t b[4];
  brj_scan_px_area_t a = {0, 0, 2480, 3484};
  ASSERT_EQ_INT(brj_scan_req_start(b, sizeof b, 300, BRJ_SCAN_COLOR, 50, 50, &a), 0);
  ASSERT_EQ_INT(brj_scan_req_lease(b, sizeof b, 300, BRJ_SCAN_COLOR), 0);
  ASSERT_EQ_INT(brj_scan_req_adf_probe(b, sizeof b), 0);
  ASSERT_EQ_INT(brj_scan_req_query(b, 3), 0);
}

// --- replies (scan.md §3, §6) ---

TEST(greeting_parse) {
  ASSERT_EQ_INT(brj_scan_parse_greeting("+OK 200"), BRJ_GREETING_READY);
  ASSERT_EQ_INT(brj_scan_parse_greeting("-NG 401"), BRJ_GREETING_BUSY);
  ASSERT_EQ_INT(brj_scan_parse_greeting("garbage"), BRJ_GREETING_BAD);
  ASSERT_EQ_INT(brj_scan_parse_greeting(""), BRJ_GREETING_BAD);
  ASSERT_EQ_INT(brj_scan_parse_greeting(NULL), BRJ_GREETING_BAD);
}

static const uint8_t lease_fb[] = "\x00\x1d\x00" "300,300,2,213,2527,295,3484,"; // + NUL

TEST(lease_parse) {
  brj_scan_lease_t l;
  ASSERT_EQ_INT(sizeof lease_fb, 32);
  ASSERT_EQ_INT(brj_scan_parse_lease(lease_fb, sizeof lease_fb, &l), 32);
  ASSERT_EQ_INT(l.status, 0);
  ASSERT_EQ_INT(l.xdpi, 300);
  ASSERT_EQ_INT(l.ydpi, 300);
  ASSERT_EQ_INT(l.adf, 2);
  ASSERT_EQ_INT(l.width_mm, 213);
  ASSERT_EQ_INT(l.width_px, 2527);
  ASSERT_EQ_INT(l.height_mm, 295);
  ASSERT_EQ_INT(l.height_px, 3484);
  ASSERT_EQ_INT(brj_scan_parse_lease(lease_fb, 10, &l), 0);
  ASSERT_EQ_INT(brj_scan_parse_lease(lease_fb, 2, &l), 0);
  uint8_t bad[sizeof lease_fb];
  memcpy(bad, lease_fb, sizeof bad);
  bad[3 + 4] = 'x'; // "300,x00,..."
  ASSERT_EQ_INT(brj_scan_parse_lease(bad, sizeof bad, &l), -1);
}

TEST(lease_parse_too_few_fields) {
  static const uint8_t b[] = "\x00\x08\x00" "300,300,"; // + NUL
  brj_scan_lease_t l;
  ASSERT_EQ_INT(brj_scan_parse_lease(b, sizeof b, &l), -1);
}

TEST(lease_adf_loaded) {
  static const uint8_t b[] = "\x00\x18\x00" "300,300,1,213,2527,0,0,"; // + NUL
  brj_scan_lease_t l;
  ASSERT_EQ_INT(brj_scan_parse_lease(b, sizeof b, &l), (int)sizeof b);
  ASSERT_EQ_INT(l.adf, 1);
  ASSERT_EQ_INT(l.height_mm, 0);
  ASSERT_EQ_INT(l.height_px, 0);
}

TEST(lease_grey_1200) {
  // scan.md §3: Grey at 1200 leases 600x1200
  static const uint8_t b[] = "\x00\x1f\x00" "600,1200,2,213,5055,295,13937,"; // + NUL
  brj_scan_lease_t l;
  ASSERT_EQ_INT(brj_scan_parse_lease(b, sizeof b, &l), (int)sizeof b);
  ASSERT_EQ_INT(l.xdpi, 600);
  ASSERT_EQ_INT(l.ydpi, 1200);
  ASSERT_EQ_INT(l.height_px, 13937);
}

static const uint8_t query_reply[30] = {
    0xc1, 0x00, 0x1c, 0x09, 0xff, 0x3f, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x04,
    0x01, 0x01, 0x01, 0x02, 0x01, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x01};

TEST(query_reply_parse) {
  ASSERT_EQ_INT(brj_scan_parse_query_reply(query_reply, 30), 30);
  ASSERT_EQ_INT(brj_scan_parse_query_reply(query_reply, 12), 0);
  ASSERT_EQ_INT(brj_scan_parse_query_reply(query_reply, 0), 0);
  uint8_t bad[30];
  memcpy(bad, query_reply, 30);
  bad[0] = 0x00;
  ASSERT_EQ_INT(brj_scan_parse_query_reply(bad, 30), -1);
}

// --- image chunks (scan.md §4) ---

TEST(chunk_row) {
  static const uint8_t b[] = {0x42, 0x07, 0x00, 0x01, 0x00, 0x84, 0x00, 0x00,
                              0x00, 0x00, 0x03, 0x00, 0xaa, 0xbb, 0xcc};
  brj_scan_chunk_t c;
  brj_scan_next_chunk(b, sizeof b, &c);
  ASSERT_EQ_INT(c.kind, BRJ_CHUNK_ROW);
  ASSERT_EQ_INT(c.id, 0x42);
  ASSERT_EQ_INT(c.page, 1);
  ASSERT_EQ_INT(c.len, 3);
  ASSERT_TRUE(c.payload == b + 12);
  ASSERT_EQ_INT(c.consumed, 15);
  brj_scan_next_chunk(b, 11, &c);
  ASSERT_EQ_INT(c.kind, BRJ_CHUNK_NEED_MORE);
  ASSERT_EQ_INT(c.consumed, 0);
  brj_scan_next_chunk(b, 14, &c); // header complete, payload not
  ASSERT_EQ_INT(c.kind, BRJ_CHUNK_NEED_MORE);
  brj_scan_next_chunk(b, 0, &c);
  ASSERT_EQ_INT(c.kind, BRJ_CHUNK_NEED_MORE);
}

TEST(chunk_jpeg_and_raw_row) {
  static const uint8_t j[] = {0x64, 0x07, 0x00, 0x01, 0x00, 0x84, 0x10, 0x00,
                              0x00, 0x00, 0x02, 0x00, 0xff, 0xd8};
  brj_scan_chunk_t c;
  brj_scan_next_chunk(j, sizeof j, &c);
  ASSERT_EQ_INT(c.kind, BRJ_CHUNK_JPEG);
  ASSERT_EQ_INT(c.rows_done, 16);
  ASSERT_EQ_INT(c.len, 2);
  ASSERT_EQ_INT(c.consumed, 14);
  static const uint8_t r[] = {0x40, 0x07, 0x00, 0x03, 0x00, 0x84, 0x00, 0x00,
                              0x00, 0x00, 0x01, 0x00, 0x55};
  brj_scan_next_chunk(r, sizeof r, &c);
  ASSERT_EQ_INT(c.kind, BRJ_CHUNK_RAW_ROW);
  ASSERT_EQ_INT(c.page, 3);
  ASSERT_EQ_INT(c.consumed, 13);
}

TEST(chunk_page_end_and_session_end) {
  static const uint8_t b[] = {0x82, 0x07, 0x00, 0x02, 0x00, 0x84,
                              0x00, 0x00, 0x00, 0x00, 0x80};
  brj_scan_chunk_t c;
  brj_scan_next_chunk(b, sizeof b, &c);
  ASSERT_EQ_INT(c.kind, BRJ_CHUNK_PAGE_END);
  ASSERT_EQ_INT(c.page, 2);
  ASSERT_EQ_INT(c.consumed, 10);
  brj_scan_next_chunk(b + 10, 1, &c);
  ASSERT_EQ_INT(c.kind, BRJ_CHUNK_SESSION_END);
  ASSERT_EQ_INT(c.consumed, 1);
  brj_scan_next_chunk(b, 9, &c);
  ASSERT_EQ_INT(c.kind, BRJ_CHUNK_NEED_MORE);
}

TEST(chunk_unknown) {
  static const uint8_t st[] = {0xc3};
  brj_scan_chunk_t c;
  brj_scan_next_chunk(st, sizeof st, &c);
  ASSERT_EQ_INT(c.kind, BRJ_CHUNK_UNKNOWN);
  ASSERT_EQ_INT(c.id, 0xc3);
  ASSERT_EQ_INT(c.consumed, 1);
  // known id, wrong constant at bytes 1-2
  static const uint8_t bad[] = {0x64, 0x09, 0x00, 0x01, 0x00, 0x84, 0x00, 0x00,
                                0x00, 0x00, 0x01, 0x00, 0x00};
  brj_scan_next_chunk(bad, sizeof bad, &c);
  ASSERT_EQ_INT(c.kind, BRJ_CHUNK_UNKNOWN);
  ASSERT_EQ_INT(c.consumed, 1);
  // payload longer than the device's 65524-byte maximum
  static const uint8_t big[] = {0x64, 0x07, 0x00, 0x01, 0x00, 0x84,
                                0x00, 0x00, 0x00, 0x00, 0xf5, 0xff};
  brj_scan_next_chunk(big, sizeof big, &c);
  ASSERT_EQ_INT(c.kind, BRJ_CHUNK_UNKNOWN);
  // the cancel acknowledgement (scan.md §6) is a lone 0x83
  static const uint8_t ack[] = {0x83};
  brj_scan_next_chunk(ack, 1, &c);
  ASSERT_EQ_INT(c.kind, BRJ_CHUNK_UNKNOWN);
  ASSERT_EQ_INT(c.id, 0x83);
}

RUN_TESTS()
