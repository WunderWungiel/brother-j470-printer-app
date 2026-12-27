// SPDX-License-Identifier: GPL-3.0-or-later
// Plain paper at Normal quality with the colour, ink curves and dot method of
// Brother's Windows driver (docs/protocol/hbp.md §7.7).
#ifndef BRJ_PLAIN_H
#define BRJ_PLAIN_H

#include "hbp_settings.h"
#include "head.h"
#include "kernel.h"
#include "page.h"

#include <stdbool.h>
#include <stdint.h>

// One per job: the noise runs on from page to page, so page 2 depends on
// page 1.
typedef struct brj_plain_s brj_plain_t;

// s must be mode Normal. head NULL: no head correction. NULL on bad
// arguments or out of memory. s and head are copied.
brj_plain_t *brj_plain_new(const brj_hbp_settings_t *s, const brj_head_t *head);
// Emits every data row of the page, whose area must be set to the settings'
// source size. turned: turn it by 180 degrees. out->nozzle may be NULL
// without head data. false: out of memory, or out said so.
bool brj_plain_page(brj_plain_t *p, const brj_page_t *page, bool turned,
                    const brj_kernel_out_t *out);
void brj_plain_free(brj_plain_t *p);

// One colour to C, M, Y, K ink, 0..1023, after the ink curves and total limit.
void brj_plain_rgb_to_cmyk(uint8_t r, uint8_t g, uint8_t b, int16_t out[4]);

#endif
