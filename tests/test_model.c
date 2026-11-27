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

TEST(res_300) {
  const brj_model_t *m = brj_model_j470dw();
  ASSERT_TRUE(m->num_resolutions >= 1);
  ASSERT_EQ_INT(m->resolutions[0], 300);
}

RUN_TESTS()
