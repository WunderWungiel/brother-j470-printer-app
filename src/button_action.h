// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef BRJ_BUTTON_ACTION_H
#define BRJ_BUTTON_ACTION_H

#include "buttons.h"

// Pick a timestamped stem, trying suffixes _2 through _99 if needed.
bool brj_button_file_stem(const char *folder, brj_skey_func_t f, const struct tm *when,
                          const char *ext, char *stem, size_t len);
brj_scan_result_t brj_button_run(const brj_buttons_cfg_t *c, const brj_buttons_conf_t *conf,
    brj_skey_func_t f, const char *host, bool (*canceled)(void *), void *cancel_ctx,
    const struct tm *when, int *pages, char *err, size_t errlen);

// Call after joining button workers, before destroying their logging context.
void brj_button_commands_stop_logging(const brj_buttons_cfg_t *c);

#endif
