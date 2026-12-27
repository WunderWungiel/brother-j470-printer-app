// SPDX-License-Identifier: GPL-3.0-or-later
// Pass engine: which row goes to which head pass and nozzle, and when a pass
// is sent. Follows Brother's Windows driver (docs/protocol/hbp.md §7.0);
// tests/test_hbp_replay.c feeds the rows of its captures back through it and
// expects the same bytes.
//
// Lengths down the page are feed units, 1/24000 inch. Nozzles are 80 apart.
#ifndef BRJ_HBP_PASSES_H
#define BRJ_HBP_PASSES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Brother's print modes (its quality codes 205, 201, 500, 508, 600, 700).
typedef enum {
  BRJ_MODE_DRAFT,  // 600 x 300 dots per inch, 3 dot sizes
  BRJ_MODE_NORMAL, // 600 x 300, 4 dot sizes
  BRJ_MODE_PHOTO,  // 1200 x 1200, 4 passes
  BRJ_MODE_SMALL,  // 600 x 1200, 4 passes: small glossy sheets at Fast
  BRJ_MODE_FINE,   // 1200 x 1200, 8 or 16 passes
  BRJ_MODE_BEST,   // 1200 x 1200, 20 passes
} brj_mode_t;

typedef struct brj_pass_layout_s {
  enum {
    BRJ_PASS_FOLLOW, // each pass starts at the first line with ink
    BRJ_PASS_GRID,   // evenly spaced passes
    BRJ_PASS_RAMP,   // borderless: closer passes at the top and bottom edge
    BRJ_PASS_GROUP,  // envelopes: groups of overlapping passes
  } kind;
  uint8_t rows;           // nozzles per colour and pass
  uint8_t unit;           // height of one row
  uint8_t passes;         // passes that overlap
  uint8_t split;          // rows each input row is spread over by masks
  uint8_t first, last;    // header P, bytes 2 and 3
  unsigned top;           // position of the first row
  unsigned start;         // rows fed before the first pass
  // RAMP only, in rows: feeds inside the top and bottom edge, and the rest of
  // the page at which the bottom edge starts; then the number of passes in
  // the table and the last nozzle its first closing pass uses.
  unsigned in, out, near_end, phases, tail;
} brj_pass_layout_t;

// interlaced: photo and inkjet paper, whose Fine mode has 16 passes.
const brj_pass_layout_t *brj_pass_layout(brj_mode_t mode, bool borderless,
                                         bool envelope, bool interlaced);

// Writes len bytes; false stops the engine.
typedef bool (*brj_write_fn)(void *ctx, const void *buf, size_t len);

typedef struct {
  brj_write_fn write;
  // Before each pass sent, with the rows it covers: true sends D FF, false
  // D 00. NULL: no D.
  bool (*direction)(void *ctx, unsigned rows);
  // Once per page, when the sheet no longer has to be held for the page after
  // it (where Windows sends `t`). May be NULL.
  void (*release)(void *ctx);
  void *ctx;
} brj_passes_out_t;

typedef struct brj_passes_s brj_passes_t;

// planes: 4 (C, M, Y, K) or 1 (K). bits: per dot, 2 or 4. page_units: height
// of the printable area.
brj_passes_t *brj_passes_new(const brj_pass_layout_t *layout, unsigned planes,
                             unsigned bits, size_t row_bytes,
                             unsigned page_units, const brj_passes_out_t *out);
void brj_passes_free(brj_passes_t *p);

bool brj_passes_page_begin(brj_passes_t *p);
// The next row, top to bottom; planes == NULL or planes[i] == NULL is blank.
bool brj_passes_row(brj_passes_t *p, const uint8_t *const *planes);
// Sends the passes still open and feeds the sheet to its end.
bool brj_passes_page_end(brj_passes_t *p);

// The nozzle of the row after the next `ahead` rows, header P's first added.
unsigned brj_passes_nozzle(const brj_passes_t *p, unsigned ahead);
// Position reached so far.
unsigned brj_passes_position(const brj_passes_t *p);

#endif
