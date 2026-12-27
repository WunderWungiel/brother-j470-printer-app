// SPDX-License-Identifier: GPL-3.0-or-later
// Tables for the plain-paper path (libbrj/plain.c). Data: plain_tables.c.
#ifndef BRJ_PLAIN_TABLES_H
#define BRJ_PLAIN_TABLES_H

#include <stdint.h>

// RGB lattice, index (r*17 + g)*17 + b, to C, M, Y, K in 0..1023.
extern const uint16_t brj_plain_grid[4913][4];
// Ink curves, 0..65535. mono is indexed by 255 - grey.
extern const uint16_t brj_plain_curve_cmy[256];
extern const uint16_t brj_plain_curve_k[256];
extern const uint16_t brj_plain_curve_mono[256];
// Two-sided pages: colour, grey (printed with all four inks), shared curves.
extern const uint16_t brj_plain_grid_duplex[4913][4];
extern const uint16_t brj_plain_grid_duplex_grey[4913][4];
extern const uint16_t brj_plain_curve_duplex_cmy[256];
extern const uint16_t brj_plain_curve_duplex_k[256];
extern const int16_t brj_plain_noise[65536]; // 256 x 256 threshold noise
extern const int16_t brj_plain_seed[256];    // cyan's starting error, repeated
extern const int16_t brj_pass_noise[1024];   // spreads Best's dots over passes
// Index (b*17 + g)*17 + r of the position inside a lattice cell: bit k set
// when Brother's weight for corner k is one below the formula's.
extern const uint8_t brj_plain_weight_fix[4913];

#endif
