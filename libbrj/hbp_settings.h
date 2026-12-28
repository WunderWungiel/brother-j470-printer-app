// SPDX-License-Identifier: GPL-3.0-or-later
// IPP-level job request -> resolved Brother HBP settings.
//
// Requests the device can't do are downgraded to the nearest valid setting
// and explained in `warning`; only an unknown or unmeasured size fails.
#ifndef BRJ_HBP_SETTINGS_H
#define BRJ_HBP_SETTINGS_H

#include "filters.h"
#include "hbp_passes.h"
#include "model.h"

#include <cups/ipp.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum { BRJ_DUPLEX_NONE, BRJ_DUPLEX_LONG, BRJ_DUPLEX_SHORT } brj_duplex_t;

typedef enum {
  BRJ_BIDI_AUTO, // as Brother's dialog sets it for the paper and quality
  BRJ_BIDI_ON, // the head prints both ways: faster
  BRJ_BIDI_OFF
} brj_bidi_t;

// Brother's colour tables.
typedef enum {
  BRJ_COLORS_AUTO,    // vivid on plain paper, natural on every other
  BRJ_COLORS_NATURAL,
  BRJ_COLORS_VIVID,
  BRJ_COLORS_NONE     // no colour matching
} brj_colors_t;

typedef struct brj_hbp_request_s {
  const char *media, *media_type, *sides; // IPP keywords; NULL = default
  bool color;
  ipp_quality_t quality;
  bool photographic; // brother-quality=photographic
  brj_bidi_t bidirectional; // brother-bidirectional
  brj_colors_t color_mode;  // brother-color-mode
  bool slow_drying;  // brother-slow-drying: plain paper that dries slowly
  bool enhance;      // brother-color-enhancement=on, with the values below
  brj_enhance_t enhancement;
  bool landscape;    // the page was turned from landscape: see filters.h
  int duplex_mode;   // brother-two-sided-mode: 0, 1 or 2 (still less ink)
  bool ink_save;     // brother-ink-save=on
  bool dither;         // brother-halftone=dither
  bool speed_transfer; // brother-transfer=speed: JPEG where Brother's driver can
  bool borderless;   // all four media-col margins are 0
  bool printer_colors; // plain paper: imitate the printer's own rendering
                       // instead of Brother's Windows driver
} brj_hbp_request_t;

typedef struct brj_hbp_settings_s {
  brj_mode_t mode;
  bool color;      // the stream carries C, M, Y, K; else K only
  bool grey;       // a greyscale job in a colour stream: two-sided pages, and
                   // paper that takes no black ink
  bool use_k, borderless;
  bool exact;      // Brother's own halftoning (libbrj/dots.c)
  brj_duplex_t duplex;
  int duplex_mode;     // header '2S'
  bool enhance;        // Brother's colour enhancement (filters.h)
  brj_enhance_t enhancement;
  bool landscape;      // where the enhancement takes its levels from
  bool ink_save;       // Brother's filter (filters.h), not ink_scale
  bool slow_drying;    // prints with the ink of two-sided pages
  brj_colors_t colors; // never AUTO
  bool dither;         // ordered thresholds instead of diffusion
  bool jpeg;           // pages go out as JPEG (hbp_jpeg.h), not as dots
  brj_media_size_t size;
  const brj_media_type_t *type;
  brj_hbp_layout_t layout; // size.hbp or size.hbp_borderless
  // Header fields (hbp.md §4.2).
  uint8_t hbp_media, thickness, R[2], D, I, P[3], US[4];
  bool direction_rule;            // a D of its own before every pass (§7.0)
  const brj_pass_layout_t *passes;
  // The page the driver works on: printable area in pixels of src_dpi. A
  // turned page (long-edge back) keeps its size.
  unsigned src_dpi, src_width, src_height;
  unsigned band_lines;            // source lines per band (§7.0)
  // Data rows: x_dpi dots by y_dpi rows, padded to whole groups of 8 source
  // pixels. The dots of the padding stay empty.
  unsigned x_dpi, y_dpi, bits, levels; // levels = highest dot size
  unsigned width_px;                   // dots per row, without padding
  size_t row_bytes;
  float ink_scale;                   // 1.0; less for ink-save, and for draft
                                     // where the mode isn't BRJ_MODE_DRAFT
  char warning[256];                 // "" unless the request was downgraded
} brj_hbp_settings_t;

// Fills everything that follows from mode, layout, color, type, size and
// borderless, with the direction Brother's dialog has for the mode.
void brj_hbp_set_mode(brj_hbp_settings_t *s, brj_mode_t mode);

// Where the printable area starts on an input page of in_w x in_h pixels at
// dpi, in pixels of dpi. Borderless, a page of the size Brother's Windows
// driver asks programs for fits exactly; one of the paper's size is centred.
void brj_hbp_area_origin(const brj_hbp_layout_t *l, unsigned in_w,
                         unsigned in_h, unsigned dpi, int *x, int *y);

// Whether a page of in_w x in_h pixels at dpi is to be enlarged: borderless, and
// of the paper's size. Then *w x *h is the page Windows asks programs for.
bool brj_hbp_enlarged(const brj_hbp_layout_t *l, unsigned in_w, unsigned in_h,
                      unsigned dpi, unsigned *w, unsigned *h);

// The values of the colour enhancement: option name without the "brother-",
// range -most .. most, and place in brj_enhance_t.
typedef struct {
  const char *name;
  int most;
  size_t offset;
} brj_enhance_value_t;
enum { BRJ_ENHANCE_VALUES = 7 };
extern const brj_enhance_value_t brj_enhance_values[BRJ_ENHANCE_VALUES];

// Sets one of them. false: no such name, or not a number in its range.
bool brj_enhance_set(brj_enhance_t *e, const char *name, const char *value);

// false only when HBP can't print this at all (unknown or unmeasured size);
// err says why.
bool brj_hbp_resolve(const brj_model_t *m, const brj_hbp_request_t *rq,
                     brj_hbp_settings_t *out, char *err, size_t errlen);

#endif
