// SPDX-License-Identifier: GPL-3.0-or-later
#define _POSIX_C_SOURCE 200809L
#include "util.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <sys/stat.h>
#include <time.h>

#define SLEEP_SLICE_MS 50

int64_t brj_now_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

bool brj_make_dirs(const char *dir) {
  char path[PATH_MAX];
  if (snprintf(path, sizeof path, "%s", dir) >= (int)sizeof path) {
    errno = ENAMETOOLONG;
    return false;
  }
  if (!*path) {
    errno = ENOENT;
    return false;
  }
  for (char *s = path + 1; *s; s++) {
    if (*s != '/')
      continue;
    *s = '\0';
    if (mkdir(path, 0700) != 0 && errno != EEXIST)
      return false;
    *s = '/';
  }
  if (mkdir(path, 0700) != 0 && errno != EEXIST)
    return false;
  struct stat st;
  if (stat(path, &st) != 0)
    return false;
  if (!S_ISDIR(st.st_mode)) {
    errno = ENOTDIR;
    return false;
  }
  return true;
}

bool brj_sleep_cancelable(int ms, bool (*canceled)(void *ctx), void *ctx) {
  int64_t deadline = brj_now_ms() + ms;
  for (;;) {
    if (canceled && canceled(ctx))
      return true;
    int64_t left = deadline - brj_now_ms();
    if (left <= 0)
      return false;
    long slice = left < SLEEP_SLICE_MS ? (long)left : SLEEP_SLICE_MS;
    struct timespec ts = {0, slice * 1000000L};
    nanosleep(&ts, NULL); // a signal only shortens this slice
  }
}
