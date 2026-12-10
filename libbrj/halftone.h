// SPDX-License-Identifier: GPL-3.0-or-later
// Streaming serpentine Floyd-Steinberg error diffusion for one plane, with
// packing into HBP pixel fields (docs/protocol/hbp.md §4.3).
#ifndef BRJ_HALFTONE_H
#define BRJ_HALFTONE_H

#include <stdbool.h>
#include <stdint.h>

typedef struct brj_halftone_s brj_halftone_t;

// levels: highest output level (plain 4, HQ 3); level q stands for ink
// q*255/levels. bits: field width (4 or 2), must hold `levels`.
// NULL on bad arguments or out of memory.
brj_halftone_t *brj_halftone_new(unsigned width, unsigned levels, unsigned bits);
// in: width ink values 0..255. out: ceil(width*bits/8) bytes, MSB first, pad
// bits 0. Ink 0 always prints nothing. Returns true if any pixel is non-zero.
bool brj_halftone_row(brj_halftone_t *h, const uint8_t *in, uint8_t *out);
void brj_halftone_free(brj_halftone_t *h);

#endif
