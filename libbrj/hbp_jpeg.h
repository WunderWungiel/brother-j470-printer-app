// SPDX-License-Identifier: GPL-3.0-or-later
// Pages as JPEG: the Windows driver's "speed" transfer, where the printer
// makes the colours and dots itself (docs/protocol/hbp.md §4.5).
#ifndef BRJ_HBP_JPEG_H
#define BRJ_HBP_JPEG_H

#include "hbp_settings.h"
#include "hbp_writer.h"
#include "page.h"

// Writes one whole page, header to end mark. The page's area must be set as
// for brj_dots_page. *len: bytes written.
bool brj_hbp_jpeg_page(const brj_hbp_settings_t *s, const brj_page_t *page,
                       brj_write_fn fn, void *ctx, size_t *len);

#endif
