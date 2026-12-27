// SPDX-License-Identifier: GPL-3.0-or-later
#include "rendering.h"
#include "test.h"

#define A4 "iso_a4_210x297mm"
#define DL "iso_dl_110x220mm"
#define EXECUTIVE "na_executive_7.25x10.5in"

static bool native(brj_hbp_request_t rq) {
  const char *reason = NULL;
  return brj_auto_native(brj_model_j470dw(), &rq, &reason);
}
#define NATIVE(...) \
  native((brj_hbp_request_t){.quality = IPP_QUALITY_NORMAL, __VA_ARGS__})
#define DRAFT(...) \
  native((brj_hbp_request_t){.quality = IPP_QUALITY_DRAFT, __VA_ARGS__})

TEST(plain_paper_is_native) {
  ASSERT_TRUE(NATIVE(.media = A4, .media_type = "stationery"));
  ASSERT_TRUE(NATIVE(.media = A4));
  ASSERT_TRUE(NATIVE(.media = NULL));
}

TEST(unknown_type_counts_as_plain) {
  ASSERT_TRUE(NATIVE(.media = A4, .media_type = "labels"));
}

TEST(types_the_printer_substitutes_are_native) {
  static const char *const types[] = {
    "stationery-heavyweight", "photographic-matte", "photographic-high-gloss",
    "transparency"
  };
  for (size_t i = 0; i < sizeof(types) / sizeof(types[0]); i++) {
    ASSERT_TRUE(NATIVE(.media = A4, .media_type = types[i]));
    ASSERT_TRUE(NATIVE(.media = A4, .media_type = types[i], .borderless = true));
  }
}

TEST(glossy_goes_to_the_printer_even_as_draft) {
  ASSERT_TRUE(!NATIVE(.media = A4, .media_type = "photographic-glossy"));
  ASSERT_TRUE(!DRAFT(.media = A4, .media_type = "photographic-glossy"));
}

TEST(inkjet_goes_to_the_printer_unless_draft) {
  ASSERT_TRUE(!NATIVE(.media = A4, .media_type = "stationery-inkjet"));
  ASSERT_TRUE(DRAFT(.media = A4, .media_type = "stationery-inkjet"));
}

// Not checked on paper natively yet.
TEST(custom_sizes_go_to_the_printer) {
  ASSERT_TRUE(!NATIVE(.media = "custom_t_100x150mm", .media_type = "stationery"));
  ASSERT_TRUE(!DRAFT(.media = "custom_t_100x150mm", .media_type = "envelope"));
  ASSERT_TRUE(NATIVE(.media = "custom_t_100x150mm", .media_type = "stationery-heavyweight"));
  ASSERT_TRUE(NATIVE(.media = "custom_t_100x150mm", .ink_save = true));
  ASSERT_TRUE(NATIVE(.media = A4, .media_type = "envelope"));
}

TEST(plain_draft_is_native) {
  ASSERT_TRUE(DRAFT(.media = A4, .media_type = "stationery"));
}

// Not checked on paper natively, so not even draft goes there.
TEST(plain_and_inkjet_borderless_go_to_the_printer) {
  ASSERT_TRUE(!DRAFT(.media = A4, .media_type = "stationery-inkjet",
                     .borderless = true));
  ASSERT_TRUE(!NATIVE(.media = A4, .borderless = true));
  ASSERT_TRUE(!DRAFT(.media = A4, .borderless = true));
}

// Printed with borders either way, so it is an ordinary plain page.
TEST(borderless_on_a_size_without_it_is_native) {
  ASSERT_TRUE(NATIVE(.media = EXECUTIVE, .borderless = true));
}

TEST(envelopes_go_to_the_printer) {
  ASSERT_TRUE(!NATIVE(.media = DL));
  ASSERT_TRUE(!DRAFT(.media = DL));
  ASSERT_TRUE(!NATIVE(.media = DL, .media_type = "photographic-matte"));
}

TEST(ink_save_is_always_native) {
  ASSERT_TRUE(NATIVE(.media = A4, .ink_save = true,
                     .media_type = "photographic-glossy"));
  ASSERT_TRUE(NATIVE(.media = A4, .ink_save = true, .borderless = true));
  ASSERT_TRUE(NATIVE(.media = DL, .ink_save = true));
}

TEST(sizes_the_printer_lacks_are_native) {
  ASSERT_TRUE(NATIVE(.media = "na_legal_8.5x14in"));
  ASSERT_TRUE(NATIVE(.media = "na_legal_8.5x14in",
                     .media_type = "photographic-glossy"));
}

TEST(says_why) {
  const char *reason = NULL;
  brj_auto_native(brj_model_j470dw(),
                  &(brj_hbp_request_t){.media = DL,
                                       .quality = IPP_QUALITY_NORMAL},
                  &reason);
  ASSERT_EQ_STR(reason, "envelope");
  brj_auto_native(brj_model_j470dw(),
                  &(brj_hbp_request_t){.media = A4,
                                       .media_type = "photographic-matte",
                                       .quality = IPP_QUALITY_DRAFT},
                  &reason);
  ASSERT_EQ_STR(reason, "media type only native has");
}

RUN_TESTS()

TEST(dither_follows_the_paper_route) {
  ASSERT_TRUE(NATIVE(.media = A4, .dither = true));
  ASSERT_TRUE(DRAFT(.media = A4, .dither = true));
  ASSERT_TRUE(!NATIVE(.media = A4, .media_type = "photographic-glossy", .dither = true));
}
