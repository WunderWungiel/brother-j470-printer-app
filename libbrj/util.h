// SPDX-License-Identifier: GPL-3.0-or-later
// Small helpers shared by libbrj and the service.
#ifndef BRJ_UTIL_H
#define BRJ_UTIL_H

#include <stdbool.h>
#include <stdint.h>

// Monotonic clock in milliseconds.
int64_t brj_now_ms(void);

// mkdir -p, with mode 0700 for any component it creates. false with errno
// set if a component can't be created or the result is not a directory.
bool brj_make_dirs(const char *dir);

// Sleeps ms, checking canceled(ctx) (may be NULL) about every 50 ms.
// Returns true if it was canceled.
bool brj_sleep_cancelable(int ms, bool (*canceled)(void *ctx), void *ctx);

#endif
