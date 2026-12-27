// SPDX-License-Identifier: GPL-3.0-or-later
#include "brj.h"
#include "test.h"

#include <math.h>

static brj_hbp_request_t req(const char *media, const char *type) {
  brj_hbp_request_t rq = {0};
  rq.media = media;
  rq.media_type = type;
  rq.color = true;
  rq.quality = IPP_QUALITY_NORMAL;
  return rq;
}

static bool resolve(const brj_hbp_request_t *rq, brj_hbp_settings_t *s) {
  char err[256] = "";
  return brj_hbp_resolve(brj_model_j470dw(), rq, s, err, sizeof(err));
}

#define A4 "iso_a4_210x297mm"

TEST(settings_a4_plain_color) {
  brj_hbp_request_t rq = req(A4, "stationery");
  brj_hbp_settings_t s;
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_EQ_INT(s.mode, BRJ_HBP_PLAIN);
  ASSERT_EQ_INT(s.I, 0x41);
  ASSERT_EQ_INT(s.R[0], 2);
  ASSERT_EQ_INT(s.R[1], 1);
  ASSERT_EQ_INT(s.P[0], 0x80);
  ASSERT_EQ_INT(s.P[1], 1);
  ASSERT_EQ_INT(s.P[2], 0xD1);
  ASSERT_EQ_INT(s.US[0], 2);
  ASSERT_EQ_INT(s.US[1], 1);
  ASSERT_EQ_INT(s.US[2], 0);
  ASSERT_EQ_INT(s.US[3], 0x51);
  ASSERT_EQ_INT(s.rows_per_pass, 209);
  ASSERT_EQ_INT(s.pass_feed, 16720);
  ASSERT_EQ_INT(s.x_dpi, 600);
  ASSERT_EQ_INT(s.y_dpi, 300);
  ASSERT_EQ_INT(s.bits, 4);
  ASSERT_EQ_INT(s.levels, 4);
  ASSERT_EQ_INT(s.width_px, 4808);
  ASSERT_EQ_INT(s.feed_total, 291440);
  ASSERT_TRUE(s.layout == &s.size->hbp);
  ASSERT_TRUE(s.color);
  ASSERT_TRUE(s.use_k);
  ASSERT_TRUE(s.bidir);
  ASSERT_TRUE(!s.borderless);
  ASSERT_EQ_INT(s.duplex, BRJ_DUPLEX_NONE);
  ASSERT_EQ_INT(s.thickness, 0);
  ASSERT_EQ_INT(s.hbp_media, 0);
  ASSERT_EQ_STR(s.warning, "");
}

TEST(settings_mono) {
  brj_hbp_request_t rq = req(A4, "stationery");
  rq.color = false;
  brj_hbp_settings_t s;
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_EQ_INT(s.I, 0x40);
  ASSERT_TRUE(!s.color);
}

TEST(settings_glossy_hq) {
  brj_hbp_request_t rq = req(A4, "photographic-glossy");
  brj_hbp_settings_t s;
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_EQ_INT(s.mode, BRJ_HBP_HQ);
  ASSERT_EQ_INT(s.R[0], 3);
  ASSERT_EQ_INT(s.R[1], 6);
  ASSERT_EQ_INT(s.I, 0x31);
  ASSERT_EQ_INT(s.US[0], 0);
  ASSERT_EQ_INT(s.US[1], 1);
  ASSERT_EQ_INT(s.US[2], 0);
  ASSERT_EQ_INT(s.US[3], 0x53);
  ASSERT_EQ_INT(s.P[1], 7);
  ASSERT_EQ_INT(s.P[2], 0xD1);
  ASSERT_EQ_INT(s.rows_per_pass, 203);
  ASSERT_EQ_INT(s.pass_feed, 2030);
  ASSERT_EQ_INT(s.x_dpi, 1200);
  ASSERT_EQ_INT(s.y_dpi, 2400);
  ASSERT_EQ_INT(s.bits, 2);
  ASSERT_EQ_INT(s.levels, 3);
  ASSERT_TRUE(!s.use_k);
  ASSERT_EQ_INT(s.width_px, 9616);
  ASSERT_EQ_INT(s.hbp_media, 6);
  ASSERT_EQ_INT(s.feed_total, 290290);
}

TEST(settings_hq_mono_is_composite) {
  brj_hbp_request_t rq = req(A4, "photographic-glossy");
  rq.color = false;
  brj_hbp_settings_t s;
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_EQ_INT(s.I, 0x31);
  ASSERT_TRUE(s.color);
  ASSERT_TRUE(!s.use_k);
}

TEST(settings_transparency_R) {
  brj_hbp_request_t rq = req(A4, "transparency");
  brj_hbp_settings_t s;
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_EQ_INT(s.R[0], 3);
  ASSERT_EQ_INT(s.R[1], 4);
  ASSERT_EQ_INT(s.hbp_media, 4);
}

TEST(settings_borderless_4x6_glossy) {
  brj_hbp_request_t rq = req("na_index-4x6_4x6in", "photographic-glossy");
  rq.borderless = true;
  brj_hbp_settings_t s;
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_TRUE(s.borderless);
  ASSERT_EQ_INT(s.P[0], 0x80);
  ASSERT_EQ_INT(s.P[1], 0);
  ASSERT_EQ_INT(s.P[2], 0xCA);
  ASSERT_TRUE(s.layout == &s.size->hbp_borderless);
  ASSERT_EQ_INT(s.width_px, 2 * 2384);
  ASSERT_EQ_INT(s.feed_total, 159320);
  ASSERT_EQ_STR(s.warning, "");
}

TEST(settings_borderless_plain) {
  brj_hbp_request_t rq = req(A4, "stationery");
  rq.borderless = true;
  brj_hbp_settings_t s;
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_TRUE(s.borderless);
  ASSERT_EQ_INT(s.P[1], 0);
  ASSERT_EQ_INT(s.P[2], 0xD1);
  ASSERT_EQ_INT(s.rows_per_pass, 210);
  ASSERT_EQ_INT(s.pass_feed, 16800);
  ASSERT_EQ_INT(s.width_px, 4944);
  ASSERT_EQ_INT(s.feed_total, 289920);
}

TEST(settings_borderless_unsupported_size) {
  brj_hbp_request_t rq = req("iso_a5_148x210mm", "stationery");
  rq.borderless = true;
  brj_hbp_settings_t s;
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_TRUE(!s.borderless);
  ASSERT_TRUE(s.layout == &s.size->hbp);
  ASSERT_TRUE(strstr(s.warning, "borderless") != NULL);
}

TEST(settings_transparency_no_borderless) {
  brj_hbp_request_t rq = req(A4, "transparency");
  rq.borderless = true;
  brj_hbp_settings_t s;
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_TRUE(!s.borderless);
  ASSERT_EQ_INT(s.P[1], 7);
  ASSERT_TRUE(strstr(s.warning, "borderless") != NULL);
}

TEST(settings_duplex_non_plain) {
  brj_hbp_request_t rq = req(A4, "photographic-glossy");
  rq.sides = "two-sided-long-edge";
  brj_hbp_settings_t s;
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_EQ_INT(s.duplex, BRJ_DUPLEX_NONE);
  ASSERT_TRUE(s.warning[0] != '\0');
}

TEST(settings_short_edge_forbidden_size) {
  brj_hbp_request_t rq = req("iso_a6_105x148mm", "stationery");
  rq.sides = "two-sided-short-edge";
  brj_hbp_settings_t s;
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_EQ_INT(s.duplex, BRJ_DUPLEX_NONE);
  ASSERT_TRUE(s.warning[0] != '\0');
}

TEST(settings_short_edge_borderless_forbidden) {
  brj_hbp_request_t rq = req(A4, "stationery");
  rq.sides = "two-sided-short-edge";
  rq.borderless = true;
  brj_hbp_settings_t s;
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_TRUE(s.borderless);
  ASSERT_EQ_INT(s.duplex, BRJ_DUPLEX_NONE);
  ASSERT_TRUE(s.warning[0] != '\0');
}

// The Brother PPD forbids long-edge duplex on the same sizes as short-edge.
TEST(settings_long_edge_forbidden_size) {
  static const char *const sizes[] = {
      "iso_a6_105x148mm", "na_index-4x6_4x6in", "na_index-5x8_5x8in",
      "oe_photo-l_3.5x5in", "na_5x7_5x7in"};
  for (size_t i = 0; i < sizeof sizes / sizeof sizes[0]; i++) {
    brj_hbp_request_t rq = req(sizes[i], "stationery");
    rq.sides = "two-sided-long-edge";
    brj_hbp_settings_t s;
    ASSERT_TRUE(resolve(&rq, &s));
    ASSERT_EQ_INT(s.duplex, BRJ_DUPLEX_NONE);
    ASSERT_TRUE(s.warning[0] != '\0');
  }
}

TEST(settings_long_edge_borderless_forbidden) {
  brj_hbp_request_t rq = req(A4, "stationery");
  rq.sides = "two-sided-long-edge";
  rq.borderless = true;
  brj_hbp_settings_t s;
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_TRUE(s.borderless);
  ASSERT_EQ_INT(s.duplex, BRJ_DUPLEX_NONE);
  ASSERT_TRUE(s.warning[0] != '\0');
}

TEST(settings_duplex_long_a5) {
  brj_hbp_request_t rq = req("iso_a5_148x210mm", "stationery");
  rq.sides = "two-sided-long-edge";
  brj_hbp_settings_t s;
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_EQ_INT(s.duplex, BRJ_DUPLEX_LONG);
  ASSERT_EQ_STR(s.warning, "");
}

TEST(settings_duplex_long_a4) {
  brj_hbp_request_t rq = req(A4, "stationery");
  rq.sides = "two-sided-long-edge";
  brj_hbp_settings_t s;
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_EQ_INT(s.duplex, BRJ_DUPLEX_LONG);
  ASSERT_EQ_STR(s.warning, "");
}

TEST(settings_duplex_short_a4) {
  brj_hbp_request_t rq = req(A4, "stationery");
  rq.sides = "two-sided-short-edge";
  brj_hbp_settings_t s;
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_EQ_INT(s.duplex, BRJ_DUPLEX_SHORT);
  ASSERT_EQ_STR(s.warning, "");
}

TEST(settings_one_sided_no_warning) {
  brj_hbp_request_t rq = req(A4, "photographic-glossy");
  rq.sides = "one-sided";
  brj_hbp_settings_t s;
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_EQ_INT(s.duplex, BRJ_DUPLEX_NONE);
  ASSERT_EQ_STR(s.warning, "");
}

TEST(settings_envelope_thickness) {
  brj_hbp_request_t rq = req("iso_dl_110x220mm", "stationery");
  brj_hbp_settings_t s;
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_EQ_INT(s.thickness, 4);
  ASSERT_EQ_INT(s.P[1], 0);
  ASSERT_EQ_INT(s.P[2], 0xD1);
  ASSERT_EQ_INT(s.rows_per_pass, 210);
  ASSERT_EQ_INT(s.pass_feed, 16800);
}

TEST(settings_envelope_hq_falls_back_to_plain) {
  brj_hbp_request_t rq = req("iso_dl_110x220mm", "photographic-glossy");
  brj_hbp_settings_t s;
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_EQ_INT(s.mode, BRJ_HBP_PLAIN);
  ASSERT_EQ_INT(s.thickness, 4);
  ASSERT_TRUE(s.feed_total > 0);
  ASSERT_TRUE(strstr(s.warning, "envelope") != NULL);
}

TEST(settings_heavyweight) {
  brj_hbp_request_t rq = req(A4, "stationery-heavyweight");
  brj_hbp_settings_t s;
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_EQ_INT(s.thickness, 2);
  ASSERT_EQ_INT(s.hbp_media, 0);
  ASSERT_EQ_INT(s.mode, BRJ_HBP_PLAIN);
}

TEST(settings_photo_on_plain) {
  brj_hbp_request_t rq = req(A4, "stationery");
  rq.photographic = true;
  brj_hbp_settings_t s;
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_EQ_INT(s.mode, BRJ_HBP_PLAIN);
  ASSERT_TRUE(strstr(s.warning, "photographic") != NULL);
}

TEST(settings_high_is_normal) {
  brj_hbp_request_t rq = req(A4, "stationery");
  rq.quality = IPP_QUALITY_HIGH;
  brj_hbp_settings_t s;
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_TRUE(s.bidir);
  ASSERT_TRUE(s.ink_scale == 1.0f);
}

TEST(settings_high_hq_stays_bidir) {
  brj_hbp_request_t rq = req(A4, "photographic-glossy");
  rq.quality = IPP_QUALITY_HIGH;
  brj_hbp_settings_t s;
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_TRUE(s.bidir);
}

TEST(settings_ink_scale) {
  brj_hbp_request_t rq = req(A4, "stationery");
  rq.quality = IPP_QUALITY_DRAFT;
  rq.ink_save = true;
  brj_hbp_settings_t s;
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_TRUE(fabsf(s.ink_scale - 0.56f) < 1e-6f);

  brj_hbp_request_t rq2 = req(A4, "stationery");
  ASSERT_TRUE(resolve(&rq2, &s));
  ASSERT_TRUE(fabsf(s.ink_scale - 1.0f) < 1e-6f);
}

TEST(settings_unknown_size) {
  brj_hbp_request_t rq = req("iso_a3_297x420mm", "stationery");
  brj_hbp_settings_t s;
  char err[256] = "";
  ASSERT_TRUE(!brj_hbp_resolve(brj_model_j470dw(), &rq, &s, err, sizeof(err)));
  ASSERT_TRUE(err[0] != '\0');
}

TEST(settings_null_size_is_a4) {
  brj_hbp_request_t rq = req(NULL, NULL);
  brj_hbp_settings_t s;
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_EQ_STR(s.size->pwg_name, A4);
  ASSERT_EQ_STR(s.type->pwg, "stationery");
}

TEST(settings_unknown_type) {
  brj_hbp_request_t rq = req(A4, "foo");
  brj_hbp_settings_t s;
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_EQ_STR(s.type->pwg, "stationery");
  ASSERT_EQ_INT(s.mode, BRJ_HBP_PLAIN);
}

TEST(settings_warnings_accumulate) {
  brj_hbp_request_t rq = req("iso_a5_148x210mm", "photographic-glossy");
  rq.borderless = true;
  rq.sides = "two-sided-long-edge";
  brj_hbp_settings_t s;
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_TRUE(strstr(s.warning, "borderless") != NULL);
  ASSERT_TRUE(strstr(s.warning, "two-sided") != NULL);
}

RUN_TESTS()
