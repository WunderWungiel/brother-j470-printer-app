// SPDX-License-Identifier: GPL-3.0-or-later
#include "system_config.h"
#include "test.h"

#include <limits.h>

TEST(short_durations) {
  ASSERT_EQ_INT(brj_parse_duration_ms("1", 120000), 1);
  ASSERT_EQ_INT(brj_parse_duration_ms("65535", 120000), 65535);
}

TEST(durations_above_port_range) {
  ASSERT_EQ_INT(brj_parse_duration_ms("65536", 120000), 65536);
  ASSERT_EQ_INT(brj_parse_duration_ms("120000", 300000), 120000);
  ASSERT_EQ_INT(brj_parse_duration_ms("300000", 120000), 300000);
}

TEST(maximum_duration) {
  char limit[32];
  snprintf(limit, sizeof limit, "%d", INT_MAX);
  ASSERT_EQ_INT(brj_parse_duration_ms(limit, 120000), INT_MAX);
}

TEST(invalid_durations_use_defaults) {
  char above_limit[32];
  snprintf(above_limit, sizeof above_limit, "%u", (unsigned)INT_MAX + 1U);
  const char *invalid[] = {
    NULL, "", " ", "0", "-1", "abc", "1000ms", "0x1000",
    above_limit, "99999999999999999999999999999999999999"
  };
  for (size_t i = 0; i < sizeof invalid / sizeof invalid[0]; i++) {
    ASSERT_EQ_INT(brj_parse_duration_ms(invalid[i], 120000), 120000);
    ASSERT_EQ_INT(brj_parse_duration_ms(invalid[i], 300000), 300000);
  }
}

RUN_TESTS()
