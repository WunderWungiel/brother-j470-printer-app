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
  uint8_t size_code;            // header 's'; 0xFF: custom, by its width
  int16_t S[4];                 // header 'S', upright page
  unsigned width_px, height_px; // printable area
  int left_px, top_px;          // its corner on the paper; borderless: outside
  // Borderless: the enlarged page Brother's Windows driver has programs draw
  // on, BRJ_BLEED larger than the paper both ways.
  unsigned page_w, page_h;
  uint16_t custom_width;        // of custom paper, in 1/90 inch, after 's'
} brj_hbp_layout_t;
enum { BRJ_BLEED = 212 };

typedef struct brj_media_size_s {
  const char *pwg_name; // e.g. "iso_a4_210x297mm"
  int width, length;    // hundredths of mm
  bool borderless;      // printable with 0 margins
  bool envelope;        // forces thickness Env
  bool duplex_ok;       // hbp.md §2: two-sided printing (either edge) allowed
  bool native_only;     // the printer's own IPP service has no such size
  bool photo_sheet;     // glossy paper of this size has a Fast mode of its own
  brj_hbp_layout_t hbp, hbp_borderless;
} brj_media_size_t;

// Paper as Brother's Windows driver tells it apart.
typedef enum {
  BRJ_PAPER_PLAIN,
  BRJ_PAPER_INKJET,
  BRJ_PAPER_MATTE,      // inkjet's colours, other head corrections
  BRJ_PAPER_GLOSSY,
  BRJ_PAPER_HIGH_GLOSS,
  BRJ_PAPER_TRANSPARENCY
} brj_paper_t;

typedef struct brj_media_type_s {
  const char *pwg;   // IPP media-type keyword
  uint8_t hbp_media; // header 'N 05'
  uint8_t thickness; // header 'N 04' (0 Regular, 2 Thick)
  brj_paper_t paper;
  bool borderless_ok, duplex_ok;
} brj_media_type_t;

// Whose requests and image processing a scan follows (scan.md §9).
typedef enum {
  BRJ_SCAN_PROFILE_COMPAT, // brscan4's requests, the image as the scanner sends it
  BRJ_SCAN_PROFILE_WIA,    // Brother's Windows WIA 2 driver
  BRJ_SCAN_PROFILE_TWAIN   // Brother's Windows TWAIN driver
} brj_scan_profile_t;

// Sizes the Windows drivers work with, in 1/1000 in.
typedef struct brj_scan_win_s {
  int doc_width, glass_length, feeder_length;               // the paper
  int area_width, glass_area_length, feeder_area_length;    // what can be scanned of it
} brj_scan_win_t;

// Scanner limits, docs/protocol/scan.md §3 and §5.
typedef struct brj_scan_caps_s {
  const int *resolutions;     // native square dpi in every mode, ascending (scan.md §3)
  size_t num_resolutions;
  int max_width;              // hundredths of mm: 21000
  int flatbed_max_length;     // hundredths of mm: 29500 (lease h_mm)
  int adf_max_length;         // hundredths of mm: 35560 (legal; what brscan4 asks for)
  int origin_x_300, origin_y_300; // device origin offset in 1/300 in (scan.md §5)
  brj_scan_profile_t profile;
  brj_scan_win_t win;             // Windows profiles only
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
// The same model with its scanner in another profile.
const brj_model_t *brj_model_j470dw_scan(brj_scan_profile_t p);
// "compat", "windows-wia" or "windows-twain".
bool brj_scan_profile_from_name(const char *name, brj_scan_profile_t *out);

// NULL if the model has no size with this PWG name.
const brj_media_size_t *brj_model_find_size(const brj_model_t *m,
                                            const char *pwg_name);

// Custom paper: any other size within the limits of Brother's dialog, given by
// a PWG name with its dimensions. envelope: prints like the envelopes above.
// false: not such a name, or too small or too large.
bool brj_model_custom_size(const char *pwg_name, bool envelope,
                           brj_media_size_t *out);
enum { // hundredths of mm
  BRJ_CUSTOM_MIN_WIDTH = 8890, BRJ_CUSTOM_MIN_LENGTH = 12700,
  BRJ_CUSTOM_MAX_WIDTH = 21590, BRJ_CUSTOM_MAX_LENGTH = 35560
};

// NULL if the model has no media type with this PWG keyword.
const brj_media_type_t *brj_model_find_type(const brj_model_t *m,
                                            const char *pwg);

// true if dpi is in c's native list (false for a NULL c).
bool brj_scan_caps_has_dpi(const brj_scan_caps_t *c, int dpi);

#endif
