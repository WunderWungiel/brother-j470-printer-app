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

// The printable areas of Brother's Windows driver, docs/protocol/hbp.md §7.0.
TEST(windows_areas) {
  static const struct {
    const char *name;
    int code;
    unsigned w, h;
    int x, y, S[4];
    unsigned bw, bh; // borderless
    int bx, by;
    unsigned pw, ph;
  } t[] = {
      {"iso_a4_210x297mm", 1, 4820, 6876, 68, 68, {68, 68, 68, 72}, 5080, 7136, 44, 44, 5172, 7228},
      {"na_letter_8.5x11in", 0, 4960, 6460, 68, 68, {68, 72, 68, 72}, 5172, 6720, 68, 44, 5312, 6812},
      {"na_legal_8.5x14in", 2, 4960, 8260, 68, 68, {68, 72, 68, 72}, 0, 0, 0, 0, 0, 0},
      {"na_executive_7.25x10.5in", 3, 4212, 6160, 68, 68, {68, 72, 68, 68}, 0, 0, 0, 0, 0, 0},
      {"iso_a5_148x210mm", 7, 3356, 4820, 68, 68, {68, 72, 68, 72}, 0, 0, 0, 0, 0, 0},
      {"iso_a6_105x148mm", 11, 2340, 3356, 68, 68, {68, 72, 68, 72}, 2600, 3616, 44, 44, 2692, 3708},
      {"na_index-4x6_4x6in", 20, 2260, 3460, 68, 68, {68, 72, 68, 72}, 2520, 3720, 44, 44, 2612, 3812},
      {"oe_photo-l_3.5x5in", 24, 1960, 2860, 68, 68, {68, 72, 68, 72}, 2220, 3120, 44, 44, 2312, 3212},
      {"na_5x7_5x7in", 25, 2860, 4060, 68, 68, {68, 72, 68, 72}, 3120, 4320, 44, 44, 3212, 4412},
      {"na_index-5x8_5x8in", 19, 2860, 4660, 68, 68, {68, 72, 68, 72}, 3120, 4920, 44, 44, 3212, 5012},
      {"iso_c5_162x229mm", 6, 3688, 4372, 68, 516, {516, 520, 68, 68}, 0, 0, 0, 0, 0, 0},
      {"iso_dl_110x220mm", 10, 2460, 4160, 68, 516, {516, 520, 68, 68}, 0, 0, 0, 0, 0, 0},
      {"na_number-10_4.125x9.5in", 12, 2336, 4664, 68, 516, {516, 520, 68, 68}, 0, 0, 0, 0, 0, 0},
      {"na_monarch_3.875x7.5in", 13, 2184, 3464, 68, 516, {516, 520, 68, 72}, 0, 0, 0, 0, 0, 0}};
  const brj_model_t *m = brj_model_j470dw();
  ASSERT_EQ_INT(m->num_sizes, sizeof t / sizeof *t);
  for (size_t i = 0; i < sizeof t / sizeof *t; i++) {
    const brj_media_size_t *z = brj_model_find_size(m, t[i].name);
    ASSERT_TRUE(z && z->hbp.valid);
    ASSERT_EQ_INT(z->hbp.size_code, t[i].code);
    ASSERT_EQ_INT(z->hbp.width_px, t[i].w);
    ASSERT_EQ_INT(z->hbp.height_px, t[i].h);
    ASSERT_EQ_INT(z->hbp.left_px, t[i].x);
    ASSERT_EQ_INT(z->hbp.top_px, t[i].y);
    for (int k = 0; k < 4; k++)
      ASSERT_EQ_INT(z->hbp.S[k], t[i].S[k]);
    const brj_hbp_layout_t *b = &z->hbp_borderless;
    ASSERT_EQ_INT(b->valid, t[i].bw != 0);
    if (!b->valid)
      continue;
    ASSERT_EQ_INT(b->size_code, t[i].code);
    ASSERT_EQ_INT(b->width_px, t[i].bw);
    ASSERT_EQ_INT(b->height_px, t[i].bh);
    ASSERT_EQ_INT(b->page_w, t[i].pw);
    ASSERT_EQ_INT(b->page_h, t[i].ph);
    ASSERT_EQ_INT(b->left_px + BRJ_BLEED / 2, t[i].bx);
    ASSERT_EQ_INT(b->top_px + BRJ_BLEED / 2, t[i].by);
    ASSERT_EQ_INT(b->S[0], -62);
    ASSERT_EQ_INT(b->S[1], -58);
    ASSERT_EQ_INT(b->S[2], t[i].code ? -62 : -38);
    ASSERT_EQ_INT(b->S[3], t[i].code ? -58 : -34);
  }
}

// The printer's own IPP service has no Legal: only native HBP prints it.
TEST(legal_is_native_only) {
  const brj_model_t *m = brj_model_j470dw();
  for (size_t i = 0; i < m->num_sizes; i++)
    ASSERT_EQ_INT(m->sizes[i].native_only,
                  strcmp(m->sizes[i].pwg_name, "na_legal_8.5x14in") == 0);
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
