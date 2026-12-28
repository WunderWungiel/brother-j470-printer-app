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
  ASSERT_EQ_INT(s.mode, BRJ_MODE_NORMAL);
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
  ASSERT_EQ_INT(s.x_dpi, 600);
  ASSERT_EQ_INT(s.y_dpi, 300);
  ASSERT_EQ_INT(s.bits, 4);
  ASSERT_EQ_INT(s.levels, 4);
  ASSERT_EQ_INT(s.width_px, 4820);
  ASSERT_EQ_INT(s.row_bytes, 2412); // padded to 4824 dots
  ASSERT_EQ_INT(s.band_lines, 344);
  ASSERT_TRUE(s.direction_rule);
  ASSERT_EQ_INT(s.layout.width_px, s.size.hbp.width_px);
  ASSERT_TRUE(s.color);
  ASSERT_TRUE(s.use_k);
  ASSERT_EQ_INT(s.D, 0x00);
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
  ASSERT_EQ_INT(s.mode, BRJ_MODE_FINE);
  ASSERT_EQ_INT(s.R[0], 3);
  ASSERT_EQ_INT(s.R[1], 6);
  ASSERT_EQ_INT(s.I, 0x31);
  ASSERT_EQ_INT(s.US[0], 0);
  ASSERT_EQ_INT(s.US[1], 1);
  ASSERT_EQ_INT(s.US[2], 0);
  ASSERT_EQ_INT(s.US[3], 0x53);
  ASSERT_EQ_INT(s.P[1], 7);
  ASSERT_EQ_INT(s.P[2], 0xD1);
  ASSERT_EQ_INT(s.x_dpi, 1200);
  ASSERT_EQ_INT(s.y_dpi, 1200);
  ASSERT_EQ_INT(s.bits, 2);
  ASSERT_EQ_INT(s.levels, 3);
  ASSERT_TRUE(!s.use_k);
  ASSERT_EQ_INT(s.width_px, 9640);
  ASSERT_EQ_INT(s.row_bytes, 2412);
  ASSERT_EQ_INT(s.passes->passes, 16);
  ASSERT_EQ_INT(s.hbp_media, 6);
}

TEST(settings_hq_mono_is_composite) {
  brj_hbp_request_t rq = req(A4, "photographic-glossy");
  rq.color = false;
  brj_hbp_settings_t s;
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_EQ_INT(s.I, 0x31);
  ASSERT_TRUE(s.color && s.grey);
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
  ASSERT_EQ_INT(s.layout.width_px, s.size.hbp_borderless.width_px);
  ASSERT_EQ_INT(s.width_px, 2 * 2520);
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
  ASSERT_EQ_INT(s.width_px, 5080);
}

TEST(settings_borderless_unsupported_size) {
  brj_hbp_request_t rq = req("iso_a5_148x210mm", "stationery");
  rq.borderless = true;
  brj_hbp_settings_t s;
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_TRUE(!s.borderless);
  ASSERT_EQ_INT(s.layout.width_px, s.size.hbp.width_px);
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
}

TEST(settings_envelope_hq_falls_back_to_plain) {
  brj_hbp_request_t rq = req("iso_dl_110x220mm", "photographic-glossy");
  brj_hbp_settings_t s;
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_EQ_INT(s.mode, BRJ_MODE_NORMAL);
  ASSERT_EQ_INT(s.thickness, 4);
  ASSERT_TRUE(strstr(s.warning, "envelope") != NULL);
}

TEST(settings_heavyweight) {
  brj_hbp_request_t rq = req(A4, "stationery-heavyweight");
  brj_hbp_settings_t s;
  // Brother's driver knows thick paper only in custom sizes; elsewhere it
  // prints as plain paper, two-sided too (captures random470/s_*).
  rq.sides = "two-sided-long-edge";
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_EQ_INT(s.thickness, 0);
  ASSERT_EQ_INT(s.hbp_media, 0);
  ASSERT_EQ_INT(s.D, 0x00);
  ASSERT_EQ_INT(s.duplex, BRJ_DUPLEX_LONG);
  ASSERT_EQ_INT(s.warning[0], 0);
  rq = req("custom_t_100x150mm", "stationery-heavyweight");
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_EQ_INT(s.thickness, 2);
  ASSERT_EQ_INT(s.D, 0xFF);
}

// Brother's driver has no borderless Draft.
TEST(settings_borderless_draft_is_normal) {
  brj_hbp_request_t rq = req(A4, "stationery");
  rq.quality = IPP_QUALITY_DRAFT;
  rq.borderless = true;
  brj_hbp_settings_t s;
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_EQ_INT(s.mode, BRJ_MODE_NORMAL);
  ASSERT_EQ_INT(s.src_dpi, 600);
  ASSERT_EQ_INT(s.D, 0x00);
}

// Where the driver itself turns both directions on, "off" does nothing.
TEST(settings_forced_both_ways) {
  static const struct {
    const char *type;
    ipp_quality_t quality;
    uint8_t D;
  } t[] = {{"stationery-inkjet", IPP_QUALITY_NORMAL, 0x00},
           {"photographic-matte", IPP_QUALITY_NORMAL, 0x00},
           {"photographic-glossy", IPP_QUALITY_DRAFT, 0x00},
           {"photographic-high-gloss", IPP_QUALITY_DRAFT, 0x00},
           {"stationery-inkjet", IPP_QUALITY_DRAFT, 0xFF},
           {"stationery-inkjet", IPP_QUALITY_HIGH, 0xFF},
           {"photographic-glossy", IPP_QUALITY_NORMAL, 0xFF}};
  for (size_t i = 0; i < sizeof t / sizeof *t; i++) {
    brj_hbp_request_t rq = req(A4, t[i].type);
    rq.quality = t[i].quality;
    rq.bidirectional = BRJ_BIDI_OFF;
    brj_hbp_settings_t s;
    ASSERT_TRUE(resolve(&rq, &s));
    ASSERT_EQ_INT(s.D, t[i].D);
  }
}

TEST(settings_photo_on_plain) {
  brj_hbp_request_t rq = req(A4, "stationery");
  rq.photographic = true;
  brj_hbp_settings_t s;
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_EQ_INT(s.mode, BRJ_MODE_PHOTO);
  ASSERT_EQ_INT(s.D, 0xFF);
  ASSERT_EQ_INT(s.warning[0], 0);
  rq.printer_colors = true; // this path has Normal only
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_EQ_INT(s.mode, BRJ_MODE_NORMAL);
  ASSERT_TRUE(strstr(s.warning, "photographic") != NULL);
}

TEST(settings_high_is_normal) {
  brj_hbp_request_t rq = req(A4, "stationery");
  rq.quality = IPP_QUALITY_HIGH;
  brj_hbp_settings_t s;
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_EQ_INT(s.D, 0x00);
  ASSERT_TRUE(s.ink_scale == 1.0f);
}

// Brother's dialog prints photo paper one way only.
TEST(settings_photo_paper_is_one_way) {
  brj_hbp_request_t rq = req(A4, "photographic-glossy");
  brj_hbp_settings_t s;
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_EQ_INT(s.D, 0xFF);
  ASSERT_TRUE(!s.direction_rule);
}

// Modes and directions of Brother's dialog on paper other than plain (§7.0).
TEST(settings_qualities_on_other_paper) {
  static const struct {
    const char *media, *type;
    ipp_quality_t quality;
    bool photographic;
    brj_mode_t mode;
    uint8_t D;
  } t[] = {
      {A4, "photographic-glossy", IPP_QUALITY_DRAFT, false, BRJ_MODE_FINE, 0x00},
      {A4, "photographic-glossy", IPP_QUALITY_NORMAL, false, BRJ_MODE_FINE, 0xFF},
      {A4, "photographic-glossy", IPP_QUALITY_HIGH, false, BRJ_MODE_BEST, 0xFF},
      {A4, "photographic-glossy", IPP_QUALITY_HIGH, true, BRJ_MODE_FINE, 0xFF},
      {"na_index-4x6_4x6in", "photographic-high-gloss", IPP_QUALITY_DRAFT, false, BRJ_MODE_SMALL, 0x00},
      {"oe_photo-l_3.5x5in", "photographic-glossy", IPP_QUALITY_DRAFT, false, BRJ_MODE_SMALL, 0x00},
      {"na_5x7_5x7in", "photographic-glossy", IPP_QUALITY_DRAFT, false, BRJ_MODE_FINE, 0x00},
      {A4, "stationery-inkjet", IPP_QUALITY_NORMAL, false, BRJ_MODE_FINE, 0x00},
      {A4, "stationery-inkjet", IPP_QUALITY_HIGH, false, BRJ_MODE_FINE, 0xFF},
      {A4, "photographic-matte", IPP_QUALITY_NORMAL, true, BRJ_MODE_FINE, 0xFF},
      {A4, "transparency", IPP_QUALITY_DRAFT, false, BRJ_MODE_FINE, 0xFF},
  };
  for (size_t i = 0; i < sizeof t / sizeof *t; i++) {
    brj_hbp_request_t rq = req(t[i].media, t[i].type);
    rq.quality = t[i].quality;
    rq.photographic = t[i].photographic;
    brj_hbp_settings_t s;
    ASSERT_TRUE(resolve(&rq, &s));
    ASSERT_EQ_INT(s.mode, t[i].mode);
    ASSERT_EQ_INT(s.D, t[i].D);
    ASSERT_TRUE(s.exact && s.ink_scale == 1.0f);
    ASSERT_TRUE(brj_ink_set_for(&s) != NULL);
  }
}

TEST(settings_bidirectional) {
  brj_hbp_request_t rq = req(A4, "stationery");
  brj_hbp_settings_t s;
  rq.bidirectional = BRJ_BIDI_OFF;
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_EQ_INT(s.D, 0xFF);
  ASSERT_TRUE(!s.direction_rule);
  rq.bidirectional = BRJ_BIDI_ON;
  rq.photographic = true;
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_EQ_INT(s.D, 0x00);
  rq = req(A4, "photographic-glossy");
  rq.bidirectional = BRJ_BIDI_ON;
  rq.quality = IPP_QUALITY_HIGH; // Brother's Best has one direction only
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_EQ_INT(s.D, 0xFF);
}

static const brj_ink_set_t *ink_for(brj_hbp_request_t rq) {
  brj_hbp_settings_t s;
  return resolve(&rq, &s) ? brj_ink_set_for(&s) : NULL;
}

TEST(settings_color_mode) {
  brj_hbp_request_t rq = req(A4, "stationery");
  const brj_ink_set_t *vivid = ink_for(rq);
  rq.color_mode = BRJ_COLORS_VIVID; // plain paper's default
  ASSERT_TRUE(ink_for(rq) == vivid);
  rq.color_mode = BRJ_COLORS_NATURAL;
  const brj_ink_set_t *natural = ink_for(rq);
  ASSERT_TRUE(natural && natural->grid != vivid->grid);
  ASSERT_TRUE(natural->cmy == vivid->cmy);
  rq.color_mode = BRJ_COLORS_NONE;
  ASSERT_TRUE(ink_for(rq)->grid != vivid->grid && ink_for(rq)->grid != natural->grid);
  rq = req(A4, "photographic-glossy");
  natural = ink_for(rq);
  rq.color_mode = BRJ_COLORS_NATURAL; // the default of every other paper
  ASSERT_TRUE(ink_for(rq) == natural);
  rq.color_mode = BRJ_COLORS_VIVID;
  ASSERT_TRUE(ink_for(rq) && ink_for(rq) != natural);
}

TEST(settings_slow_drying) {
  brj_hbp_request_t rq = req(A4, "stationery"), two = rq;
  two.sides = "two-sided-long-edge";
  rq.slow_drying = true; // the ink of two-sided pages
  ASSERT_TRUE(ink_for(rq) == ink_for(two));
  brj_hbp_settings_t s;
  rq.color = false;
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_TRUE(s.color && s.grey);
  rq = req(A4, "photographic-glossy");
  rq.slow_drying = true;
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_TRUE(strstr(s.warning, "slow-drying") != NULL);
}

TEST(settings_enhancement) {
  brj_hbp_request_t rq = req(A4, "stationery");
  brj_enhance_t *e = &rq.enhancement;
  ASSERT_TRUE(brj_enhance_set(e, "density", "-2") && e->density == -2);
  ASSERT_TRUE(brj_enhance_set(e, "blue", "20") && e->blue == 20);
  ASSERT_TRUE(!brj_enhance_set(e, "density", "3"));
  ASSERT_TRUE(!brj_enhance_set(e, "red", "21"));
  ASSERT_TRUE(!brj_enhance_set(e, "red", "1x"));
  ASSERT_TRUE(!brj_enhance_set(e, "red", ""));
  ASSERT_TRUE(!brj_enhance_set(e, "purple", "1"));
  rq.enhance = true;
  brj_hbp_settings_t s;
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_TRUE(s.enhance && s.enhancement.density == -2);
  rq.printer_colors = true;
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_TRUE(!s.enhance && s.warning[0]);
}

TEST(settings_two_sided_mode) {
  brj_hbp_request_t rq = req(A4, "stationery");
  rq.sides = "two-sided-long-edge";
  const brj_ink_set_t *normal = ink_for(rq);
  brj_hbp_settings_t s;
  rq.duplex_mode = 1;
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_EQ_INT(s.duplex_mode, 1);
  ASSERT_TRUE(brj_ink_set_for(&s) == normal);
  rq.duplex_mode = 2;
  ASSERT_TRUE(ink_for(rq)->limit < normal->limit);
  rq.sides = "one-sided";
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_EQ_INT(s.duplex_mode, 0);
}

// Row bytes and header of every mode, from the Windows captures (hbp.md §7).
TEST(settings_every_mode) {
  static const struct {
    const char *media, *type;
    brj_mode_t mode;
    unsigned row_bytes, src_width;
    uint8_t R[2], I, P1, P2, US3, D;
  } t[] = {
      {A4, "stationery", BRJ_MODE_DRAFT, 1208, 2410, {2, 1}, 0x31, 1, 0xD1, 0x52, 0},
      {A4, "stationery", BRJ_MODE_NORMAL, 2412, 4820, {2, 1}, 0x41, 1, 0xD1, 0x51, 0},
      {A4, "stationery", BRJ_MODE_PHOTO, 2412, 4820, {3, 3}, 0x31, 3, 0xD1, 0x53, 0xFF},
      {"iso_c5_162x229mm", "stationery", BRJ_MODE_NORMAL, 1844, 3688, {2, 1}, 0x41, 0, 0xD1, 0x51, 0xFF},
      {"iso_c5_162x229mm", "stationery", BRJ_MODE_PHOTO, 1844, 3688, {3, 3}, 0x31, 0, 0xD1, 0x53, 0xFF},
      {"na_index-4x6_4x6in", "photographic-glossy", BRJ_MODE_SMALL, 566, 2260, {2, 3}, 0x31, 3, 0xD1, 0x53, 0xFF},
      {"na_index-4x6_4x6in", "photographic-glossy", BRJ_MODE_FINE, 1132, 2260, {3, 6}, 0x31, 7, 0xD1, 0x53, 0xFF},
      {"na_index-4x6_4x6in", "photographic-glossy", BRJ_MODE_BEST, 1132, 2260, {3, 6}, 0x31, 1, 0xD1, 0x53, 0xFF},
      {A4, "transparency", BRJ_MODE_FINE, 2412, 4820, {3, 4}, 0x31, 7, 0xD1, 0x53, 0xFF}};
  for (size_t i = 0; i < sizeof t / sizeof *t; i++) {
    brj_hbp_request_t rq = req(t[i].media, t[i].type);
    brj_hbp_settings_t s;
    ASSERT_TRUE(resolve(&rq, &s));
    brj_hbp_set_mode(&s, t[i].mode);
    ASSERT_EQ_INT(s.row_bytes, t[i].row_bytes);
    ASSERT_EQ_INT(s.src_width, t[i].src_width);
    ASSERT_EQ_INT(s.R[0], t[i].R[0]);
    ASSERT_EQ_INT(s.R[1], t[i].R[1]);
    ASSERT_EQ_INT(s.I, t[i].I);
    ASSERT_EQ_INT(s.P[1], t[i].P1);
    ASSERT_EQ_INT(s.P[2], t[i].P2);
    ASSERT_EQ_INT(s.US[3], t[i].US3);
    ASSERT_EQ_INT(s.D, t[i].D);
  }
}

// Where the printable area sits on the page a program sends.
TEST(settings_area_origin) {
  const brj_media_size_t *a4 = brj_model_find_size(brj_model_j470dw(), A4);
  int x, y;
  brj_hbp_area_origin(&a4->hbp, 4960, 7016, 600, &x, &y);
  ASSERT_EQ_INT(x, 68);
  ASSERT_EQ_INT(y, 68);
  brj_hbp_area_origin(&a4->hbp, 2480, 3508, 300, &x, &y);
  ASSERT_EQ_INT(x, 34);
  // Borderless: Windows' enlarged page, and one of the paper's size.
  brj_hbp_area_origin(&a4->hbp_borderless, 5172, 7228, 600, &x, &y);
  ASSERT_EQ_INT(x, 44);
  ASSERT_EQ_INT(y, 44);
  brj_hbp_area_origin(&a4->hbp_borderless, 4960, 7016, 600, &x, &y);
  ASSERT_EQ_INT(x, -62);
  ASSERT_EQ_INT(y, -62);
  brj_hbp_area_origin(&a4->hbp_borderless, 2480, 3508, 300, &x, &y);
  ASSERT_EQ_INT(x, -31);
  ASSERT_EQ_INT(y, -31);
}

// Only a borderless page of the paper's size is enlarged to Windows' page.
TEST(settings_enlarged) {
  const brj_model_t *m = brj_model_j470dw();
  unsigned w = 0, h = 0;
  for (size_t i = 0; i < m->num_sizes; i++) {
    const brj_media_size_t *z = &m->sizes[i];
    if (!z->hbp_borderless.valid)
      continue;
    for (unsigned dpi = 300; dpi <= 600; dpi += 300) {
      const unsigned pw = z->hbp_borderless.page_w * dpi / 600;
      const unsigned ph = z->hbp_borderless.page_h * dpi / 600;
      const unsigned iw = (unsigned)(z->width * (long)dpi / 2540);
      const unsigned ih = (unsigned)(z->length * (long)dpi / 2540);
      ASSERT_TRUE(brj_hbp_enlarged(&z->hbp_borderless, iw, ih, dpi, &w, &h));
      ASSERT_EQ_INT(w, pw);
      ASSERT_EQ_INT(h, ph);
      ASSERT_TRUE(brj_hbp_enlarged(&z->hbp_borderless, iw + 1, ih + 1, dpi, &w, &h));
      ASSERT_TRUE(!brj_hbp_enlarged(&z->hbp_borderless, pw, ph, dpi, &w, &h));
      ASSERT_TRUE(!brj_hbp_enlarged(&z->hbp_borderless, iw, ih / 2, dpi, &w, &h));
      ASSERT_TRUE(!brj_hbp_enlarged(&z->hbp, iw, ih, dpi, &w, &h));
    }
  }
  ASSERT_TRUE(w > 0);
}

TEST(settings_draft) {
  static const brj_hbp_request_t draft = {.media = A4, .color = true,
                                          .quality = IPP_QUALITY_DRAFT};
  brj_hbp_settings_t s;
  brj_hbp_request_t rq = draft;
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_EQ_INT(s.mode, BRJ_MODE_DRAFT); // plain paper: 300 dpi, full ink
  ASSERT_TRUE(s.ink_scale == 1.0f);
  rq.sides = "two-sided-long-edge";
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_EQ_INT(s.mode, BRJ_MODE_DRAFT);
  rq = draft;
  rq.media = "iso_c5_162x229mm";
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_EQ_INT(s.D, 0xFF); // envelopes print one way
  rq = draft;
  rq.printer_colors = true; // this path has Normal only, with less ink
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_EQ_INT(s.mode, BRJ_MODE_NORMAL);
  ASSERT_TRUE(fabsf(s.ink_scale - 0.8f) < 1e-6f);
}

TEST(settings_ink_scale) {
  brj_hbp_request_t rq = req(A4, "stationery");
  rq.ink_save = true;
  brj_hbp_settings_t s;
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_TRUE(s.ink_save && s.ink_scale == 1.0f);
  ASSERT_EQ_INT(s.band_lines, s.src_height); // one band, as on Windows
  rq.printer_colors = true; // Brother's filter belongs to the Windows colours
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_TRUE(!s.ink_save && fabsf(s.ink_scale - 0.7f) < 1e-6f);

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
  ASSERT_EQ_STR(s.size.pwg_name, A4);
  ASSERT_EQ_STR(s.type->pwg, "stationery");
}

// The papers and qualities Brother's driver sends as JPEG, captures transfer470
// and transfer471. All others print as dots without a word.
TEST(settings_speed_transfer) {
  static const struct {
    const char *media, *type, *sides;
    ipp_quality_t quality;
    bool photographic, mono, jpeg;
  } t[] = {
      {A4, "stationery", NULL, IPP_QUALITY_NORMAL, true, false, true},
      {A4, "stationery", NULL, IPP_QUALITY_NORMAL, true, true, false},
      {A4, "stationery", NULL, IPP_QUALITY_NORMAL, false, false, false},
      {A4, "stationery", NULL, IPP_QUALITY_DRAFT, false, false, false},
      {A4, "stationery", "two-sided-long-edge", IPP_QUALITY_NORMAL, true, false, false},
      {"iso_dl_110x220mm", "stationery", NULL, IPP_QUALITY_NORMAL, true, false, false},
      {A4, "stationery-inkjet", NULL, IPP_QUALITY_NORMAL, false, false, true},
      {A4, "photographic-matte", NULL, IPP_QUALITY_NORMAL, false, false, true},
      {A4, "photographic-glossy", NULL, IPP_QUALITY_DRAFT, false, false, true},
      {A4, "photographic-glossy", NULL, IPP_QUALITY_NORMAL, false, true, true},
      {A4, "photographic-glossy", NULL, IPP_QUALITY_HIGH, false, false, false},
      {A4, "transparency", NULL, IPP_QUALITY_NORMAL, false, false, false}};
  for (size_t i = 0; i < sizeof t / sizeof *t; i++) {
    brj_hbp_request_t rq = req(t[i].media, t[i].type);
    rq.sides = t[i].sides, rq.quality = t[i].quality;
    rq.photographic = t[i].photographic, rq.color = !t[i].mono;
    brj_hbp_settings_t s;
    ASSERT_TRUE(resolve(&rq, &s));
    ASSERT_TRUE(!s.jpeg);
    rq.speed_transfer = true;
    ASSERT_TRUE(resolve(&rq, &s));
    ASSERT_EQ_INT(s.jpeg, t[i].jpeg);
    ASSERT_EQ_STR(s.warning, "");
  }
}

// Captures custom470/k-duplex and k-thick2, and the printer's own limits.
TEST(settings_custom_size) {
  brj_hbp_request_t rq = req("custom_150x210mm_150x210mm", "stationery");
  brj_hbp_settings_t s;
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_EQ_INT(s.layout.size_code, 0xFF);
  ASSERT_EQ_INT(s.layout.custom_width, 531);
  ASSERT_EQ_INT(s.src_width, 3404);
  ASSERT_EQ_INT(s.src_height, 4820);
  ASSERT_EQ_INT(s.layout.S[1], 72);
  ASSERT_EQ_INT(s.layout.left_px, 68);
  rq.sides = "two-sided-long-edge";
  rq.borderless = true;
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_EQ_INT(s.duplex, BRJ_DUPLEX_NONE);
  ASSERT_TRUE(!s.borderless);
  ASSERT_TRUE(strstr(s.warning, "two-sided") && strstr(s.warning, "borderless"));
}

TEST(settings_custom_envelope) {
  brj_hbp_request_t rq = req("custom_t_100x150mm", "envelope");
  brj_hbp_settings_t s;
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_EQ_INT(s.thickness, 4);
  ASSERT_EQ_INT(s.D, 0xFF);
  ASSERT_EQ_INT(s.src_height, 2508);
  ASSERT_EQ_INT(s.layout.S[0], 516);
  ASSERT_EQ_INT(s.layout.S[1], 516);
  ASSERT_EQ_INT(s.layout.top_px, 516);
  // Heights around the driver's rounding step (captures random470/t_*).
  static const struct { const char *media; unsigned height; } t[] = {
      {"custom_t_100x152.3mm", 2560}, {"custom_t_100x202.6mm", 3752},
      {"custom_t_161.7x218.2mm", 4120}};
  for (size_t i = 0; i < sizeof t / sizeof *t; i++) {
    rq.media = t[i].media;
    ASSERT_TRUE(resolve(&rq, &s));
    ASSERT_EQ_INT(s.src_height, t[i].height);
  }
  // On a sheet that is no envelope the type means nothing.
  rq.media = A4;
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_EQ_INT(s.thickness, 0);
  ASSERT_TRUE(strstr(s.warning, "envelope") != NULL);
}

TEST(settings_custom_limits) {
  static const struct { const char *media; bool ok; } t[] = {
      {"custom_t_88.9x127mm", true},   {"custom_t_215.9x355.6mm", true},
      {"custom_t_3.5x5in", true},      {"custom_t_88.8x127mm", false},
      {"custom_t_88.9x126.9mm", false}, {"custom_t_216x355mm", false},
      {"custom_t_215x355.7mm", false}, {"iso_a3_297x420mm", false},
      {"custom_x", false},           {"custom_t_100x-150mm", false}};
  for (size_t i = 0; i < sizeof t / sizeof *t; i++) {
    brj_hbp_request_t rq = req(t[i].media, "stationery");
    brj_hbp_settings_t s;
    ASSERT_EQ_INT(resolve(&rq, &s), t[i].ok);
  }
}

TEST(settings_unknown_type) {
  brj_hbp_request_t rq = req(A4, "foo");
  brj_hbp_settings_t s;
  ASSERT_TRUE(resolve(&rq, &s));
  ASSERT_EQ_STR(s.type->pwg, "stationery");
  ASSERT_EQ_INT(s.mode, BRJ_MODE_NORMAL);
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

TEST(settings_dither) {
  brj_hbp_request_t rq = req(A4, "stationery");
  brj_hbp_settings_t s;
  ASSERT_TRUE(resolve(&rq, &s) && !s.dither);
  rq.dither = true;
  ASSERT_TRUE(resolve(&rq, &s) && s.dither);
  rq.quality = IPP_QUALITY_DRAFT;
  ASSERT_TRUE(resolve(&rq, &s) && s.dither);
  rq.slow_drying = true;
  ASSERT_TRUE(resolve(&rq, &s) && !s.dither);
  rq.slow_drying = false;
  rq.sides = "two-sided-long-edge";
  ASSERT_TRUE(resolve(&rq, &s) && !s.dither);
  rq.sides = NULL;
  rq.quality = IPP_QUALITY_NORMAL;
  rq.photographic = true;
  ASSERT_TRUE(resolve(&rq, &s) && !s.dither);
  rq.photographic = false;
  rq.printer_colors = true;
  ASSERT_TRUE(resolve(&rq, &s) && !s.dither);
  rq.printer_colors = false;
  rq.media_type = "stationery-inkjet";
  ASSERT_TRUE(resolve(&rq, &s) && !s.dither);
}
