// SPDX-License-Identifier: GPL-3.0-or-later
// MFC-J470DW data tables: media sizes, media types, margins, resolutions.
#ifndef BRJ_MODEL_H
#define BRJ_MODEL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// One (size, border) row of docs/protocol/hbp.md §7.0. Pixels are 1/600 inch.
typedef struct brj_hbp_layout_s {
  bool valid;
  uint8_t size_code;            // header 's'
  int16_t S[4];                 // header 'S', upright page
  unsigned width_px, height_px; // printable area
  int left_px, top_px;          // its corner on the paper; borderless: outside
  // Borderless: the enlarged page Brother's Windows driver has programs draw
  // on, BRJ_BLEED larger than the paper both ways.
  unsigned page_w, page_h;
} brj_hbp_layout_t;
enum { BRJ_BLEED = 212 };

typedef struct brj_media_size_s {
  const char *pwg_name; // e.g. "iso_a4_210x297mm"
  int width, length;    // hundredths of mm
  bool borderless;      // printable with 0 margins
  bool envelope;        // forces thickness Env
  bool duplex_ok;       // hbp.md §2: two-sided printing (either edge) allowed
  bool native_only;     // the printer's own IPP service has no such size
  brj_hbp_layout_t hbp, hbp_borderless;
} brj_media_size_t;

typedef struct brj_media_type_s {
  const char *pwg;   // IPP media-type keyword
  uint8_t hbp_media; // header 'N 05'
  uint8_t thickness; // header 'N 04' (0 Regular, 2 Thick)
  bool hq;           // uses HQ mode
  bool borderless_ok, duplex_ok;
  // Ink limits (hbp.md §7.6), fractions of full ink: per plane C, M, Y, K, and
  // a cap on their sum, for brother-color-match=printer and for media without
  // a kernel of their own yet. Measured from Brother's solid patches, except
  // plain C, M and Y, which match the printer's own rendering. HQ media
  // print black as composite CMY, so their K entry is unused (0).
  float ink_max[4], ink_total;
} brj_media_type_t;

// Scanner limits, docs/protocol/scan.md §3 and §5.
typedef struct brj_scan_caps_s {
  const int *resolutions;     // native square dpi in every mode, ascending (scan.md §3)
  size_t num_resolutions;
  int max_width;              // hundredths of mm: 21000
  int flatbed_max_length;     // hundredths of mm: 29500 (lease h_mm)
  int adf_max_length;         // hundredths of mm: 35560 (legal; what brscan4 asks for)
  int origin_x_300, origin_y_300; // device origin offset in 1/300 in (scan.md §5)
} brj_scan_caps_t;

typedef struct brj_model_s {
  const char *make_and_model; // "Brother MFC-J470DW"
  const char *device_id_mdl;  // "MFC-J470DW"
  const brj_media_size_t *sizes;
  size_t num_sizes;
  const brj_media_type_t *media_types;
  size_t num_media_types;
  int margin_left, margin_right, margin_top, margin_bottom; // hundredths of mm, bordered
  const int *resolutions; // dpi, ascending
  size_t num_resolutions;
  const brj_scan_caps_t *scan;
} brj_model_t;

const brj_model_t *brj_model_j470dw(void);

// NULL if the model has no size with this PWG name.
const brj_media_size_t *brj_model_find_size(const brj_model_t *m,
                                            const char *pwg_name);

// NULL if the model has no media type with this PWG keyword.
const brj_media_type_t *brj_model_find_type(const brj_model_t *m,
                                            const char *pwg);

// true if dpi is in c's native list (false for a NULL c).
bool brj_scan_caps_has_dpi(const brj_scan_caps_t *c, int dpi);

#endif
