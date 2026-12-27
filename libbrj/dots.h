// SPDX-License-Identifier: GPL-3.0-or-later
// Pages to rows of dots by the method of Brother's Windows driver
// (docs/protocol/hbp.md §7.7).
#ifndef BRJ_DOTS_H
#define BRJ_DOTS_H

#include "hbp_settings.h"
#include "head.h"
#include "kernel.h"
#include "page.h"

#include <stdbool.h>
#include <stdint.h>

// One per job: the noise runs on from page to page, so page 2 depends on
// page 1.
typedef struct brj_dots_s brj_dots_t;

// head NULL: no head correction. NULL when s has no ink tables
// (brj_ink_set_for) or out of memory. s and head are copied.
brj_dots_t *brj_dots_new(const brj_hbp_settings_t *s, const brj_head_t *head);
// Emits every data row of the page, whose area must be set to the settings'
// source size. turned: turn it by 180 degrees. out->nozzle may be NULL
// without head data. false: out of memory, or out said so.
bool brj_dots_page(brj_dots_t *p, const brj_page_t *page, bool turned,
                    const brj_kernel_out_t *out);
void brj_dots_free(brj_dots_t *p);

#endif
