// SPDX-License-Identifier: GPL-3.0-or-later
// MFC-J470DW model table.
//
// Every value comes from the device's own IPP Get-Printer-Attributes
// response, saved in tests/data/j470dw-printer-attrs.txt:
//   - sizes: media-supported, plus Legal, which only native HBP can print;
//     its custom_min/max range is BRJ_CUSTOM_*, the same as Brother's dialog;
//   - borderless: the size has a media-col-database entry with 0 margins;
//   - media_types: media-type-supported, extended with the
//     Brother media the HBP encoder can select;
//   - margins: the bordered default (media-col-default, 300 on every side);
//   - resolutions: printer-resolution-supported, plus 600 dpi for the
//     native HBP path.
// The HBP layouts and media codes come from docs/protocol/hbp.md §2, §4.2
// and §7.0 (values measured from captures of Brother's Windows driver).
#include "model.h"

#include <cups/cups.h>
#include <cups/pwg.h>
#include <string.h>

// HBP layouts of Brother's Windows driver, hbp.md §7.0: {valid, s, S, width,
// height, left, top, enlarged page, custom width}.
#define AREA(s, w, h, s1, s3)                                              \
  {true, s, {68, s1, 68, s3}, w, h, 68, 68, 0, 0, 0}
#define ENVELOPE(s, w, h, s3)                                              \
  {true, s, {516, 520, 68, s3}, w, h, 68, 516, 0, 0, 0}
#define BLEED(s, w, h, s2, s3, pw, ph)                                     \
  {true, s, {-62, -58, s2, s3}, w, h, s2, -62, pw, ph, 0}
#define NONE {0}

// Two-sided printing, either edge, only on A4, Letter, Executive and A5, and
// never borderless (hbp.md §2: the Brother PPD forbids both DuplexTumble and
// DuplexNoTumble for every other size).
static const brj_media_size_t j470dw_sizes[] = {
    {"iso_a4_210x297mm", 21000, 29700, true, false, true, false, false,
     AREA(1, 4820, 6876, 68, 72), BLEED(1, 5080, 7136, -62, -58, 5172, 7228)},
    {"na_letter_8.5x11in", 21590, 27940, true, false, true, false, false,
     AREA(0, 4960, 6460, 72, 72), BLEED(0, 5172, 6720, -38, -34, 5312, 6812)},
    {"na_legal_8.5x14in", 21590, 35560, false, false, false, true, false,
     AREA(2, 4960, 8260, 72, 72), NONE},
    {"na_executive_7.25x10.5in", 18415, 26670, false, false, true, false, false,
     AREA(3, 4212, 6160, 72, 68), NONE},
    {"iso_a5_148x210mm", 14800, 21000, false, false, true, false, false,
     AREA(7, 3356, 4820, 72, 72), NONE},
    {"iso_a6_105x148mm", 10500, 14800, true, false, false, false, false,
     AREA(11, 2340, 3356, 72, 72), BLEED(11, 2600, 3616, -62, -58, 2692, 3708)},
    {"na_index-4x6_4x6in", 10160, 15240, true, false, false, false, true,
     AREA(20, 2260, 3460, 72, 72), BLEED(20, 2520, 3720, -62, -58, 2612, 3812)},
    {"na_index-5x8_5x8in", 12700, 20320, true, false, false, false, false,
     AREA(19, 2860, 4660, 72, 72), BLEED(19, 3120, 4920, -62, -58, 3212, 5012)},
    {"oe_photo-l_3.5x5in", 8890, 12700, true, false, false, false, true,
     AREA(24, 1960, 2860, 72, 72), BLEED(24, 2220, 3120, -62, -58, 2312, 3212)},
    {"na_5x7_5x7in", 12700, 17780, true, false, false, false, false,
     AREA(25, 2860, 4060, 72, 72), BLEED(25, 3120, 4320, -62, -58, 3212, 4412)},
    {"na_number-10_4.125x9.5in", 10477, 24130, false, true, false, false, false,
     ENVELOPE(12, 2336, 4664, 68), NONE},
    {"iso_dl_110x220mm", 11000, 22000, false, true, false, false, false,
     ENVELOPE(10, 2460, 4160, 68), NONE},
    {"na_monarch_3.875x7.5in", 9842, 19050, false, true, false, false, false,
     ENVELOPE(13, 2184, 3464, 72), NONE},
    {"iso_c5_162x229mm", 16200, 22900, false, true, false, false, false,
     ENVELOPE(6, 3688, 4372, 68), NONE},
};

// hbp.md §4.2 media codes.
static const brj_media_type_t j470dw_media_types[] = {
    {"stationery", 0, 0, BRJ_PAPER_PLAIN, true, true},
    {"stationery-heavyweight", 0, 2, BRJ_PAPER_PLAIN, true, false},
    {"envelope", 0, 4, BRJ_PAPER_PLAIN, false, false},
    {"stationery-inkjet", 1, 0, BRJ_PAPER_INKJET, true, false},
    {"photographic-matte", 1, 0, BRJ_PAPER_MATTE, true, false},
    {"photographic-glossy", 6, 0, BRJ_PAPER_GLOSSY, true, false},
    {"photographic-high-gloss", 7, 0, BRJ_PAPER_HIGH_GLOSS, true, false},
    {"transparency", 4, 0, BRJ_PAPER_TRANSPARENCY, false, false},
};

static const int j470dw_resolutions[] = {600};

// scan.md §3: square dpi the lease echoes in every mode. 1200 is left out:
// Grey at 1200 leases 600x1200.
static const int j470dw_scan_resolutions[] = {100, 150, 200, 300, 400, 600};

static const brj_scan_caps_t j470dw_scan = {
    .resolutions = j470dw_scan_resolutions,
    .num_resolutions = sizeof(j470dw_scan_resolutions) / sizeof(j470dw_scan_resolutions[0]),
    .max_width = 21000,
    .flatbed_max_length = 29500,
    .adf_max_length = 35560,
    .origin_x_300 = 25,
    .origin_y_300 = 25,
};

// Paper and scan area as the Windows drivers know them (scan.md §9).
#define J470DW_WIN(p, width, length) { \
    .resolutions = j470dw_scan_resolutions, \
    .num_resolutions = sizeof(j470dw_scan_resolutions) / sizeof(j470dw_scan_resolutions[0]), \
    .max_width = width, \
    .flatbed_max_length = length, \
    .adf_max_length = 35560, \
    .profile = p, \
    .win = {8500, 11693, 14000, 8421, 11614, 13921}, \
  }

// WIA offers the whole 8.5 in glass. TWAIN's default frame is A4.
static const brj_scan_caps_t j470dw_scan_wia = J470DW_WIN(BRJ_SCAN_PROFILE_WIA, 21590, 29695);
static const brj_scan_caps_t j470dw_scan_twain = J470DW_WIN(BRJ_SCAN_PROFILE_TWAIN, 20998, 29695);

#define J470DW(scan_caps) { \
    .make_and_model = "Brother MFC-J470DW", \
    .device_id_mdl = "MFC-J470DW", \
    .sizes = j470dw_sizes, \
    .num_sizes = sizeof(j470dw_sizes) / sizeof(j470dw_sizes[0]), \
    .media_types = j470dw_media_types, \
    .num_media_types = sizeof(j470dw_media_types) / sizeof(j470dw_media_types[0]), \
    .margin_left = 300, \
    .margin_right = 300, \
    .margin_top = 300, \
    .margin_bottom = 300, \
    .resolutions = j470dw_resolutions, \
    .num_resolutions = sizeof(j470dw_resolutions) / sizeof(j470dw_resolutions[0]), \
    .scan = &scan_caps, \
  }

static const brj_model_t j470dw = J470DW(j470dw_scan);
static const brj_model_t j470dw_wia = J470DW(j470dw_scan_wia);
static const brj_model_t j470dw_twain = J470DW(j470dw_scan_twain);

const brj_model_t *brj_model_j470dw(void) { return &j470dw; }

const brj_model_t *brj_model_j470dw_scan(brj_scan_profile_t p) {
  return p == BRJ_SCAN_PROFILE_WIA ? &j470dw_wia : p == BRJ_SCAN_PROFILE_TWAIN ? &j470dw_twain
                                                                              : &j470dw;
}

bool brj_scan_profile_from_name(const char *name, brj_scan_profile_t *out) {
  static const char *const names[] = {"compat", "windows-wia", "windows-twain"};
  for (int i = 0; i < 3; i++)
    if (strcmp(name, names[i]) == 0) {
      *out = (brj_scan_profile_t)i;
      return true;
    }
  return false;
}

const brj_media_size_t *brj_model_find_size(const brj_model_t *m,
                                            const char *pwg_name) {
  if (!m || !pwg_name)
    return NULL;
  for (size_t i = 0; i < m->num_sizes; i++)
    if (strcmp(m->sizes[i].pwg_name, pwg_name) == 0)
      return &m->sizes[i];
  return NULL;
}

// Micrometres to 1/600 inch the way Brother's driver does it: whole pixels at
// 150 dpi, times four (hbp.md §7.0).
static int pixels(int um) {
  return (int)(um * 150.0 / 25400 + 0.05) * 4;
}

bool brj_model_custom_size(const char *pwg_name, bool envelope,
                           brj_media_size_t *out) {
  const pwg_media_t *p = pwg_name ? pwgMediaForPWG(pwg_name) : NULL;
  if (!p || p->width < BRJ_CUSTOM_MIN_WIDTH || p->width > BRJ_CUSTOM_MAX_WIDTH ||
      p->length < BRJ_CUSTOM_MIN_LENGTH || p->length > BRJ_CUSTOM_MAX_LENGTH)
    return false;
  // Brother's unit is 0.1 mm.
  const int w = (p->width + 5) / 10, h = (p->length + 5) / 10;
  const int um_w = w * 100, um_h = h * 100;
  const int side = 2963, top = envelope ? 21963 : side;
  const int bottom_margin = envelope ? 21925 : side + 1; // measured: 21922..21929
  const int right = pixels(um_w - side - 1), bottom = pixels(um_h - bottom_margin);
  *out = (brj_media_size_t){
      .pwg_name = "custom", .width = p->width, .length = p->length, .envelope = envelope,
      .hbp = {.valid = true, .size_code = 0xFF, .custom_width = (uint16_t)(w * 90 / 254),
              .S = {(int16_t)pixels(top), (int16_t)(pixels(um_h) - bottom),
                    (int16_t)pixels(side), (int16_t)(pixels(um_w) - right)},
              .width_px = (unsigned)(right - pixels(side)),
              .height_px = (unsigned)(bottom - pixels(top)),
              .left_px = pixels(side), .top_px = pixels(top)}};
  return true;
}

const brj_media_type_t *brj_model_find_type(const brj_model_t *m,
                                            const char *pwg) {
  if (!m || !pwg)
    return NULL;
  for (size_t i = 0; i < m->num_media_types; i++)
    if (strcmp(m->media_types[i].pwg, pwg) == 0)
      return &m->media_types[i];
  return NULL;
}

bool brj_scan_caps_has_dpi(const brj_scan_caps_t *c, int dpi) {
  if (!c)
    return false;
  for (size_t i = 0; i < c->num_resolutions; i++)
    if (c->resolutions[i] == dpi)
      return true;
  return false;
}
