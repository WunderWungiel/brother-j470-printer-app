// MFC-J470DW data tables: media sizes, media types, margins, resolutions.
#ifndef BRJ_MODEL_H
#define BRJ_MODEL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// One (size, border) row of docs/protocol/hbp.md §7.1.
typedef struct brj_hbp_layout_s {
  bool valid;              // false: size not measured; HBP falls back to pass-through
  uint8_t size_code;       // header 's'
  int16_t S[4];            // header 'S', upright page
  unsigned width_px;       // imageable width in plain-mode pixels (600 dpi)
  unsigned height_px;      // imageable height, 600 dpi
  unsigned left_px;        // imageable left edge from page left, 600 dpi
  unsigned top_px;         // first printable line from page top, 600 dpi
  unsigned feed_total;     // plain-mode page feed total, 1/24000 in
  unsigned feed_total_hq;  // HQ-mode page feed total; 0 = HQ not measured
  unsigned ink_width_px;   // pixels Brother inks from the left; 0 = all of width_px
} brj_hbp_layout_t;

typedef struct brj_media_size_s {
  const char *pwg_name; // e.g. "iso_a4_210x297mm"
  int width, length;    // hundredths of mm
  bool borderless;      // printable with 0 margins
  bool envelope;        // forces thickness Env
  bool duplex_ok;       // hbp.md §2: two-sided printing (either edge) allowed
  brj_hbp_layout_t hbp, hbp_borderless;
} brj_media_size_t;

typedef struct brj_media_type_s {
  const char *pwg;   // IPP media-type keyword
  uint8_t hbp_media; // header 'N 05'
  uint8_t thickness; // header 'N 04' (0 Regular, 2 Thick)
  bool hq;           // uses HQ mode
  bool borderless_ok, duplex_ok;
  // Ink limits (hbp.md §7.6), fractions of full ink measured from Brother's
  // solid patches: per plane C, M, Y, K, and a cap on their sum. HQ media
  // print black as composite CMY, so their K entry is unused (0).
  float ink_max[4], ink_total;
} brj_media_type_t;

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
} brj_model_t;

const brj_model_t *brj_model_j470dw(void);

// NULL if the model has no size with this PWG name.
const brj_media_size_t *brj_model_find_size(const brj_model_t *m,
                                            const char *pwg_name);

// NULL if the model has no media type with this PWG keyword.
const brj_media_type_t *brj_model_find_type(const brj_model_t *m,
                                            const char *pwg);

#endif
