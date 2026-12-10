// SPDX-License-Identifier: GPL-3.0-or-later
#include "brj.h"
#include "test.h"

TEST(model_name) {
  ASSERT_EQ_STR(brj_model_j470dw()->make_and_model, "Brother MFC-J470DW");
}

TEST(has_a4) {
  const brj_media_size_t *s =
      brj_model_find_size(brj_model_j470dw(), "iso_a4_210x297mm");
  ASSERT_TRUE(s != NULL);
  ASSERT_EQ_INT(s->width, 21000);
  ASSERT_EQ_INT(s->length, 29700);
}

TEST(has_letter) {
  ASSERT_TRUE(brj_model_find_size(brj_model_j470dw(), "na_letter_8.5x11in") !=
              NULL);
}

TEST(a4_borderless) {
  const brj_media_size_t *s =
      brj_model_find_size(brj_model_j470dw(), "iso_a4_210x297mm");
  ASSERT_TRUE(s != NULL);
  ASSERT_TRUE(s->borderless);
}

TEST(margins_default) {
  const brj_model_t *m = brj_model_j470dw();
  ASSERT_EQ_INT(m->margin_left, 300);
  ASSERT_EQ_INT(m->margin_right, 300);
  ASSERT_EQ_INT(m->margin_top, 300);
  ASSERT_EQ_INT(m->margin_bottom, 300);
}

TEST(no_a3) {
  ASSERT_TRUE(brj_model_find_size(brj_model_j470dw(), "iso_a3_297x420mm") ==
              NULL);
}

TEST(res_300_600) {
  const brj_model_t *m = brj_model_j470dw();
  ASSERT_EQ_INT(m->num_resolutions, 2);
  ASSERT_EQ_INT(m->resolutions[0], 300);
  ASSERT_EQ_INT(m->resolutions[1], 600);
}

TEST(types_count) { ASSERT_EQ_INT(brj_model_j470dw()->num_media_types, 7); }

TEST(find_type_bp71) {
  const brj_media_type_t *t =
      brj_model_find_type(brj_model_j470dw(), "photographic-high-gloss");
  ASSERT_TRUE(t != NULL);
  ASSERT_EQ_INT(t->hbp_media, 7);
  ASSERT_TRUE(brj_model_find_type(brj_model_j470dw(), "foo") == NULL);
  ASSERT_TRUE(brj_model_find_type(brj_model_j470dw(), NULL) == NULL);
}

TEST(a4_layout) {
  const brj_media_size_t *s =
      brj_model_find_size(brj_model_j470dw(), "iso_a4_210x297mm");
  ASSERT_TRUE(s != NULL);
  ASSERT_TRUE(s->hbp.valid);
  ASSERT_EQ_INT(s->hbp.size_code, 1);
  ASSERT_EQ_INT(s->hbp.S[0], 63);
  ASSERT_EQ_INT(s->hbp.S[1], 74);
  ASSERT_EQ_INT(s->hbp.S[2], 70);
  ASSERT_EQ_INT(s->hbp.S[3], 11);
  ASSERT_EQ_INT(s->hbp.width_px, 4808);
  ASSERT_EQ_INT(s->hbp.feed_total, 291440);
}

TEST(a4_borderless_layout) {
  const brj_media_size_t *s =
      brj_model_find_size(brj_model_j470dw(), "iso_a4_210x297mm");
  ASSERT_TRUE(s != NULL);
  ASSERT_TRUE(s->hbp_borderless.valid);
  ASSERT_EQ_INT(s->hbp_borderless.S[0], -12);
  ASSERT_EQ_INT(s->hbp_borderless.S[1], -95);
  ASSERT_EQ_INT(s->hbp_borderless.S[2], 12);
  ASSERT_EQ_INT(s->hbp_borderless.S[3], -95);
  ASSERT_EQ_INT(s->hbp_borderless.feed_total, 289920);
}

TEST(dl_envelope) {
  const brj_media_size_t *s =
      brj_model_find_size(brj_model_j470dw(), "iso_dl_110x220mm");
  ASSERT_TRUE(s != NULL);
  ASSERT_TRUE(s->envelope);
  ASSERT_EQ_INT(s->hbp.size_code, 10);
  ASSERT_EQ_INT(s->hbp.S[0], 505);
  ASSERT_EQ_INT(s->hbp.S[1], 517);
}

// hbp.md §7.1: plain row 0 averages lines 74-75, HQ row 4 is line 75.
TEST(bordered_top_74) {
  const brj_media_size_t *s =
      brj_model_find_size(brj_model_j470dw(), "iso_a4_210x297mm");
  ASSERT_EQ_INT(s->hbp.top_px, 74);
  ASSERT_EQ_INT(s->hbp.left_px, 75);
  ASSERT_EQ_INT(s->hbp_borderless.top_px, 8);
}

// Brother leaves about 14 pt blank at an envelope's right edge (§7.1).
TEST(envelope_ink_width) {
  const brj_model_t *m = brj_model_j470dw();
  ASSERT_EQ_INT(brj_model_find_size(m, "iso_c5_162x229mm")->hbp.ink_width_px, 3634);
  ASSERT_EQ_INT(brj_model_find_size(m, "na_number-10_4.125x9.5in")->hbp.ink_width_px, 2284);
  ASSERT_EQ_INT(brj_model_find_size(m, "na_monarch_3.875x7.5in")->hbp.ink_width_px, 2134);
  ASSERT_EQ_INT(brj_model_find_size(m, "iso_dl_110x220mm")->hbp.ink_width_px, 2406);
  ASSERT_EQ_INT(brj_model_find_size(m, "iso_a4_210x297mm")->hbp.ink_width_px, 0);
}

TEST(a6_no_short_edge) {
  const brj_model_t *m = brj_model_j470dw();
  ASSERT_TRUE(!brj_model_find_size(m, "iso_a6_105x148mm")->duplex_ok);
  ASSERT_TRUE(brj_model_find_size(m, "iso_a4_210x297mm")->duplex_ok);
}

TEST(every_size_has_layout) {
  const brj_model_t *m = brj_model_j470dw();
  for (size_t i = 0; i < m->num_sizes; i++) {
    const brj_media_size_t *s = &m->sizes[i];
    ASSERT_TRUE(s->hbp.valid);
    ASSERT_TRUE(s->hbp.width_px > 0 && s->hbp.height_px > 0);
    ASSERT_EQ_INT(s->hbp_borderless.valid, s->borderless);
  }
}

TEST(model_scan_caps) {
  const brj_scan_caps_t *c = brj_model_j470dw()->scan;
  ASSERT_TRUE(c != NULL);
  ASSERT_EQ_INT(c->max_width, 21000);
  ASSERT_EQ_INT(c->flatbed_max_length, 29500);
  ASSERT_EQ_INT(c->adf_max_length, 35560);
  // scan.md §5: dpi/12 in both axes (25 px @300)
  ASSERT_EQ_INT(c->origin_x_300, 25);
  ASSERT_EQ_INT(c->origin_y_300, 25);
  // scan.md §3: square dpi native in every mode
  static const int want[] = {100, 150, 200, 300, 400, 600};
  ASSERT_EQ_INT(c->num_resolutions, sizeof(want) / sizeof(want[0]));
  for (size_t i = 0; i < c->num_resolutions; i++)
    ASSERT_EQ_INT(c->resolutions[i], want[i]);
  ASSERT_TRUE(brj_scan_caps_has_dpi(c, 300));
  ASSERT_TRUE(!brj_scan_caps_has_dpi(c, 1200)); // Grey leases 600x1200
  ASSERT_TRUE(!brj_scan_caps_has_dpi(c, 2400));
  ASSERT_TRUE(!brj_scan_caps_has_dpi(NULL, 300));
}

RUN_TESTS()
