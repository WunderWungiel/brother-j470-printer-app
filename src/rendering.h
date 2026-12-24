// SPDX-License-Identifier: GPL-3.0-or-later
// brother-rendering=auto: which way to print a job.
#ifndef BRJ_RENDERING_H
#define BRJ_RENDERING_H

#include <brj.h>
#include <stdbool.h>

// True for native, false for the printer's own rendering. `reason` gets a
// short phrase for the job log.
bool brj_auto_native(const brj_model_t *m, const brj_hbp_request_t *rq,
                     const char **reason);

#endif
