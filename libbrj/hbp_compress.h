// SPDX-License-Identifier: GPL-3.0-or-later
// HBP row compression (hbp.md §4.3, "Row compression").
//
// A payload is a sequence of control bytes c, each meaning "emit (c & 0x1F)
// zero bytes, then copy the next (c >> 5) bytes". Every payload decodes to
// the full row width, as Brother's do: the device does not pad short rows.
#ifndef BRJ_HBP_COMPRESS_H
#define BRJ_HBP_COMPRESS_H

#include <stddef.h>
#include <stdint.h>

// Worst case for n input bytes: n + n/7 + 2.
size_t brj_hbp_compress_bound(size_t n);

// Encodes row (n bytes) into out, which holds at least
// brj_hbp_compress_bound(n) bytes; returns the payload length. An all-zero
// row is encoded like any other: whether to send Z instead is the caller's
// choice (§7.4).
size_t brj_hbp_compress_row(const uint8_t *row, size_t n, uint8_t *out);

#endif
