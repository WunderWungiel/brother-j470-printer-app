// MFC-J470DW model table.
//
// Every value comes from the device's own IPP Get-Printer-Attributes
// response, saved in tests/data/j470dw-printer-attrs.txt:
//   - sizes: media-supported (fixed sizes; the custom_min/max range is
//     not represented here);
//   - borderless: the size has a media-col-database entry with 0 margins;
//   - media_types: media-type-supported;
//   - margins: the bordered default (media-col-default, 300 on every side);
//   - resolutions: printer-resolution-supported.
// Phase 2 extends the table from docs/protocol/hbp.md.
#include "model.h"

#include <string.h>

static const brj_media_size_t j470dw_sizes[] = {
    {"iso_a4_210x297mm", 21000, 29700, true},
    {"na_letter_8.5x11in", 21590, 27940, true},
    {"na_executive_7.25x10.5in", 18415, 26670, false},
    {"iso_a5_148x210mm", 14800, 21000, false},
    {"iso_a6_105x148mm", 10500, 14800, true},
    {"na_index-4x6_4x6in", 10160, 15240, true},
    {"na_index-5x8_5x8in", 12700, 20320, true},
    {"oe_photo-l_3.5x5in", 8890, 12700, true},
    {"na_5x7_5x7in", 12700, 17780, true},
    {"na_number-10_4.125x9.5in", 10477, 24130, false},
    {"iso_dl_110x220mm", 11000, 22000, false},
    {"na_monarch_3.875x7.5in", 9842, 19050, false},
    {"iso_c5_162x229mm", 16200, 22900, false},
};

static const char *const j470dw_media_types[] = {
    "stationery",
    "stationery-inkjet",
    "photographic-glossy",
};

static const int j470dw_resolutions[] = {300};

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
