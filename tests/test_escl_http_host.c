// SPDX-License-Identifier: GPL-3.0-or-later
#include "escl_http.h"
#include "test.h"

TEST(host_ok_local_names) {
  const char *names[] = {
    "localhost", "localhost:8632", "127.0.0.1", "127.0.0.1:8632",
    "[::1]", "[::1]:8632", "myhost", "myhost.local", "myhost.local.:8632",
    "LOCALHOST"
  };
  for (size_t i = 0; i < sizeof(names) / sizeof(*names); i++)
    ASSERT_TRUE(brj_escl_host_ok(names[i], "myhost"));
}

TEST(host_ok_refuses_others) {
  const char *names[] = {
    "", NULL, "evil.example", "localhost.evil.example", "127.0.0.1.nip.io",
    "myhost.evil.example", "10.0.0.5", "[::2]", "localhost:", "localhost:+8632",
    "localhost:65536", "localhost:8632@evil.example", "[::1]suffix"
  };
  for (size_t i = 0; i < sizeof(names) / sizeof(*names); i++)
    ASSERT_TRUE(!brj_escl_host_ok(names[i], "myhost"));
}

RUN_TESTS()
