// SPDX-License-Identifier: GPL-3.0-or-later
// Windows hands Brother's driver a page in horizontal bands, and the driver
// halftones each on its own (docs/protocol/hbp.md §7.7).
#ifndef BRJ_HBP_BAND_H
#define BRJ_HBP_BAND_H

// Height of all bands but the last on a page of `lines` lines.
unsigned brj_band_height(unsigned lines);

#endif
