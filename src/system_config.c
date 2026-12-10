// SPDX-License-Identifier: GPL-3.0-or-later
#include "system_config.h"

#include <errno.h>
#include <limits.h>
#include <stdlib.h>

int brj_parse_duration_ms(const char *value, int fallback) {
  if (!value || !*value)
    return fallback;

  char *end;
  errno = 0;
  long duration = strtol(value, &end, 10);
  if (errno == ERANGE || *end || duration <= 0 || duration > INT_MAX)
    return fallback;
  return (int)duration;
}
