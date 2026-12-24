// SPDX-License-Identifier: GPL-3.0-or-later
#define _POSIX_C_SOURCE 200809L
#include "util.h"
#include "test.h"

#include <errno.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

static bool after_three(void *ctx) { return ++*(int *)ctx > 3; }

TEST(sleep_runs_its_full_time) {
  int64_t t0 = brj_now_ms();
  ASSERT_TRUE(!brj_sleep_cancelable(120, NULL, NULL));
  ASSERT_TRUE(brj_now_ms() - t0 >= 120);
}

TEST(sleep_stops_on_cancel) {
  int calls = 0;
  int64_t t0 = brj_now_ms();
  ASSERT_TRUE(brj_sleep_cancelable(60000, after_three, &calls));
  ASSERT_TRUE(brj_now_ms() - t0 < 10000);
  calls = 3;
  ASSERT_TRUE(brj_sleep_cancelable(0, after_three, &calls));
}

TEST(make_dirs_creates_private_parents) {
  char dir[] = "/tmp/brj-util-XXXXXX", path[64];
  ASSERT_TRUE(mkdtemp(dir));
  snprintf(path, sizeof path, "%s/a/b/", dir);
  ASSERT_TRUE(brj_make_dirs(path));
  ASSERT_TRUE(brj_make_dirs(path)); // already there
  struct stat st;
  ASSERT_TRUE(stat(path, &st) == 0 && S_ISDIR(st.st_mode));
  ASSERT_EQ_INT(st.st_mode & 0077, 0);
  rmdir(path);
  snprintf(path, sizeof path, "%s/a", dir);
  rmdir(path);
  rmdir(dir);
}

TEST(make_dirs_refuses_a_file) {
  char file[] = "/tmp/brj-util-XXXXXX";
  int fd = mkstemp(file);
  ASSERT_TRUE(fd >= 0);
  close(fd);
  bool ok = brj_make_dirs(file);
  int error = errno;
  unlink(file);
  ASSERT_TRUE(!ok);
  ASSERT_EQ_INT(error, ENOTDIR);
  ASSERT_TRUE(!brj_make_dirs(""));
}

RUN_TESTS()
