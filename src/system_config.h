// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef BRJ_SYSTEM_CONFIG_H
#define BRJ_SYSTEM_CONFIG_H

// Parse a positive decimal duration in milliseconds, using fallback for
// missing or invalid values and values greater than INT_MAX.
int brj_parse_duration_ms(const char *value, int fallback);

#endif
