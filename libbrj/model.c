// SPDX-License-Identifier: GPL-3.0-or-later
// MFC-J470DW model table.
//
// Every value comes from the device's own IPP Get-Printer-Attributes
// response, saved in tests/data/j470dw-printer-attrs.txt:
//   - sizes: media-supported (fixed sizes; the custom_min/max range is
//     not represented here);
//   - borderless: the size has a media-col-database entry with 0 margins;
//   - media_types: media-type-supported, extended with the
//     Brother media the HBP encoder can select;
//   - margins: the bordered default (media-col-default, 300 on every side);
//   - resolutions: printer-resolution-supported, plus 600 dpi for the
//     native HBP path.
// The HBP layouts and media codes come from docs/protocol/hbp.md §2, §4.2
// and §7.1 (values measured from captures; no Brother data file is used).
#include "model.h"

#include <string.h>

// HBP layouts, hbp.md §7.1: {valid, s, S, W600, H600, L, T, T_end plain,
// T_end HQ, inked width}. Envelopes have no HQ capture (T_end HQ 0), and
// leave about 14 pt blank at the right (inked width < W600).
#define BORDERED(s, s1, w, h, tp, tq)                                      \
  {true, s, {63, s1, 70, 11}, w, h, 75, 74, tp, tq, 0}
#define BORDERLESS(s, w, h, tp, tq)                                        \
  {true, s, {-12, -95, 12, -95}, w, h, 8, 8, tp, tq, 0}
#define ENVELOPE(s, s1, w, h, tp, iw)                                      \
  {true, s, {505, s1, 70, 11}, w, h, 75, 517, tp, 0, iw}
#define NONE {0}

// Two-sided printing, either edge, only on A4, Letter, Executive and A5, and
// never borderless (hbp.md §2: the Brother PPD forbids both DuplexTumble and
// DuplexNoTumble for every other size).
static const brj_media_size_t j470dw_sizes[] = {
    {"iso_a4_210x297mm", 21000, 29700, true, false, true,
     BORDERED(1, 74, 4808, 6868, 291440, 290290),
     BORDERLESS(1, 4944, 7000, 289920, 295785)},
    {"na_letter_8.5x11in", 21590, 27940, true, false, true,
     BORDERED(0, 76, 4952, 6452, 274800, 274050),
     BORDERLESS(0, 5088, 6584, 273120, 279545)},
    {"na_executive_7.25x10.5in", 18415, 26670, false, false, true,
     BORDERED(3, 76, 4200, 6152, 262800, 261870), NONE},
    {"iso_a5_148x210mm", 14800, 21000, false, false, true,
     BORDERED(7, 73, 3352, 4808, 209040, 208075), NONE},
    {"iso_a6_105x148mm", 10500, 14800, true, false, false,
     BORDERED(11, 76, 2328, 3352, 150800, 150220),
     BORDERLESS(11, 2464, 3484, 155520, 155260)},
    {"na_index-4x6_4x6in", 10160, 15240, true, false, false,
     BORDERED(20, 76, 2256, 3452, 154800, 154280),
     BORDERLESS(20, 2384, 3584, 155520, 159320)},
    {"na_index-5x8_5x8in", 12700, 20320, true, false, false,
     BORDERED(19, 76, 2856, 4652, 202800, 201985),
     BORDERLESS(19, 2984, 4784, 205920, 207480)},
    {"oe_photo-l_3.5x5in", 8890, 12700, true, false, false,
     BORDERED(24, 76, 1952, 2852, 130800, 129920),
     BORDERLESS(24, 2088, 2984, 130320, 135415)},
    {"na_5x7_5x7in", 12700, 17780, true, false, false,
     BORDERED(25, 73, 2840, 4060, 179120, 178640),
     BORDERLESS(25, 2976, 4200, 180720, 184135)},
    {"na_number-10_4.125x9.5in", 10477, 24130, false, true, false,
     ENVELOPE(12, 517, 2328, 4668, 186720, 2284), NONE},
    {"iso_dl_110x220mm", 11000, 22000, false, true, false,
     ENVELOPE(10, 517, 2456, 4168, 166720, 2406), NONE},
    {"na_monarch_3.875x7.5in", 9842, 19050, false, true, false,
     ENVELOPE(13, 517, 2176, 3468, 138720, 2134), NONE},
    {"iso_c5_162x229mm", 16200, 22900, false, true, false,
     ENVELOPE(6, 514, 3680, 4376, 175040, 3634), NONE},
};

// hbp.md §4.2 media codes; HQ = every non-plain media (§2).
static const brj_media_type_t j470dw_media_types[] = {
    {"stationery", 0, 0, false, true, true, {0.570f, 0.572f, 0.587f, 0.940f}, 1.50f},
    {"stationery-heavyweight", 0, 2, false, true, false, {0.570f, 0.572f, 0.587f, 0.940f}, 1.50f},
    {"stationery-inkjet", 1, 0, true, true, false, {0.191f, 0.195f, 0.243f, 0.0f}, 0.458f},
    {"photographic-matte", 1, 0, true, true, false, {0.191f, 0.195f, 0.243f, 0.0f}, 0.458f},
    {"photographic-glossy", 6, 0, true, true, false, {0.219f, 0.250f, 0.250f, 0.0f}, 0.524f},
    {"photographic-high-gloss", 7, 0, true, true, false, {0.236f, 0.267f, 0.267f, 0.0f}, 0.561f},
    {"transparency", 4, 0, true, false, false, {0.150f, 0.189f, 0.182f, 0.0f}, 0.380f},
};

static const int j470dw_resolutions[] = {300, 600};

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

static const brj_model_t j470dw = {
    .make_and_model = "Brother MFC-J470DW",
    .device_id_mdl = "MFC-J470DW",
    .sizes = j470dw_sizes,
    .num_sizes = sizeof(j470dw_sizes) / sizeof(j470dw_sizes[0]),
    .media_types = j470dw_media_types,
    .num_media_types = sizeof(j470dw_media_types) / sizeof(j470dw_media_types[0]),
    .margin_left = 300,
    .margin_right = 300,
    .margin_top = 300,
    .margin_bottom = 300,
    .resolutions = j470dw_resolutions,
    .num_resolutions = sizeof(j470dw_resolutions) / sizeof(j470dw_resolutions[0]),
    .scan = &j470dw_scan,
};

const brj_model_t *brj_model_j470dw(void) { return &j470dw; }

const brj_media_size_t *brj_model_find_size(const brj_model_t *m,
                                            const char *pwg_name) {
  if (!m || !pwg_name)
    return NULL;
  for (size_t i = 0; i < m->num_sizes; i++)
    if (strcmp(m->sizes[i].pwg_name, pwg_name) == 0)
      return &m->sizes[i];
  return NULL;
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
