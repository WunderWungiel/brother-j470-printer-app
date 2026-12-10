// SPDX-License-Identifier: GPL-3.0-or-later
// Process-wide lock for use of the printer and scanner.
#ifndef BRJ_DEVLOCK_H
#define BRJ_DEVLOCK_H

#include <stdbool.h>

typedef enum { BRJ_DEV_FREE, BRJ_DEV_SCAN, BRJ_DEV_PRINT, BRJ_DEV_PROBE } brj_dev_owner_t;

bool brj_devlock_try(brj_dev_owner_t who);
// Wait to acquire the lock, polling the optional cancellation callback every 250 ms.
bool brj_devlock_wait(brj_dev_owner_t who, bool (*canceled)(void *), void *ctx);
void brj_devlock_release(void);
// Snapshot of the current owner.
brj_dev_owner_t brj_devlock_owner(void);

#endif
