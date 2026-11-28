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

TEST(a6_no_short_edge) {
  const brj_model_t *m = brj_model_j470dw();
  ASSERT_TRUE(!brj_model_find_size(m, "iso_a6_105x148mm")->short_edge_ok);
  ASSERT_TRUE(brj_model_find_size(m, "iso_a4_210x297mm")->short_edge_ok);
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

RUN_TESTS()
