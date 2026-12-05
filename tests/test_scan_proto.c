// Scan area conversion: mm -> device pixels, against docs/protocol/scan.md §5.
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

RUN_TESTS()
