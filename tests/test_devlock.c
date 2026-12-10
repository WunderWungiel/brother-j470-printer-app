// SPDX-License-Identifier: GPL-3.0-or-later
#define _POSIX_C_SOURCE 200809L
#include "devlock.h"
#include "test.h"

#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <time.h>

static long long now_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void pause_300_ms(void) {
  struct timespec delay = {.tv_nsec = 300000000L};
  while (nanosleep(&delay, &delay) == -1 && errno == EINTR)
    continue;
}

static void *release_after_delay(void *ctx) {
  (void)ctx;
  pause_300_ms();
  brj_devlock_release();
  return NULL;
}

static void *cancel_after_delay(void *ctx) {
  pause_300_ms();
  atomic_store((atomic_bool *)ctx, true);
  return NULL;
}

static bool canceled(void *ctx) {
  return atomic_load((atomic_bool *)ctx);
}

TEST(devlock_try_then_busy) {
  ASSERT_TRUE(brj_devlock_try(BRJ_DEV_SCAN));
  brj_dev_owner_t held = brj_devlock_owner();
  bool took_print = brj_devlock_try(BRJ_DEV_PRINT);
  brj_devlock_release();
  ASSERT_EQ_INT(held, BRJ_DEV_SCAN);
  ASSERT_TRUE(!took_print);
  ASSERT_EQ_INT(brj_devlock_owner(), BRJ_DEV_FREE);
}

TEST(devlock_wait_gets_it_after_release) {
  ASSERT_TRUE(brj_devlock_try(BRJ_DEV_SCAN));
  pthread_t th;
  long long start = now_ms();
  int rc = pthread_create(&th, NULL, release_after_delay, NULL);
  if (rc != 0)
    brj_devlock_release();
  ASSERT_EQ_INT(rc, 0);
  bool took_print = brj_devlock_wait(BRJ_DEV_PRINT, NULL, NULL);
  long long elapsed = now_ms() - start;
  pthread_join(th, NULL);
  brj_dev_owner_t held = brj_devlock_owner();
  if (took_print)
    brj_devlock_release();
  ASSERT_TRUE(took_print);
  ASSERT_TRUE(elapsed >= 250);
  ASSERT_EQ_INT(held, BRJ_DEV_PRINT);
}

TEST(devlock_wait_canceled) {
  ASSERT_TRUE(brj_devlock_try(BRJ_DEV_SCAN));
  pthread_t th;
  atomic_bool flag = false;
  long long start = now_ms();
  int rc = pthread_create(&th, NULL, cancel_after_delay, &flag);
  if (rc != 0)
    brj_devlock_release();
  ASSERT_EQ_INT(rc, 0);
  bool took_print = brj_devlock_wait(BRJ_DEV_PRINT, canceled, &flag);
  long long elapsed = now_ms() - start;
  pthread_join(th, NULL);
  brj_dev_owner_t held = brj_devlock_owner();
  brj_devlock_release();
  ASSERT_TRUE(!took_print);
  ASSERT_TRUE(elapsed < 800);
  ASSERT_EQ_INT(held, BRJ_DEV_SCAN);
}

TEST(devlock_wait_already_canceled) {
  atomic_bool flag = true;
  bool took_print = brj_devlock_wait(BRJ_DEV_PRINT, canceled, &flag);
  brj_dev_owner_t held = brj_devlock_owner();
  if (took_print)
    brj_devlock_release();
  ASSERT_TRUE(!took_print);
  ASSERT_EQ_INT(held, BRJ_DEV_FREE);
}

RUN_TESTS()
