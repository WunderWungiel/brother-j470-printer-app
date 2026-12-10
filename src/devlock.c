// SPDX-License-Identifier: GPL-3.0-or-later
#define _POSIX_C_SOURCE 200809L
#include "devlock.h"

#include <pthread.h>
#include <time.h>

static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t available = PTHREAD_COND_INITIALIZER;
static brj_dev_owner_t owner = BRJ_DEV_FREE;

bool brj_devlock_try(brj_dev_owner_t who) {
  pthread_mutex_lock(&mutex);
  bool taken = owner == BRJ_DEV_FREE && who != BRJ_DEV_FREE;
  if (taken)
    owner = who;
  pthread_mutex_unlock(&mutex);
  return taken;
}

bool brj_devlock_wait(brj_dev_owner_t who, bool (*canceled)(void *), void *ctx) {
  if (who == BRJ_DEV_FREE)
    return false;
  // Call into the job outside the mutex so it can take its own locks.
  while (!canceled || !canceled(ctx)) {
    pthread_mutex_lock(&mutex);
    if (owner == BRJ_DEV_FREE) {
      owner = who;
      pthread_mutex_unlock(&mutex);
      return true;
    }
    struct timespec deadline;
    clock_gettime(CLOCK_REALTIME, &deadline);
    deadline.tv_nsec += 250000000L;
    if (deadline.tv_nsec >= 1000000000L) {
      deadline.tv_sec++;
      deadline.tv_nsec -= 1000000000L;
    }
    pthread_cond_timedwait(&available, &mutex, &deadline);
    pthread_mutex_unlock(&mutex);
  }
  return false;
}

void brj_devlock_release(void) {
  pthread_mutex_lock(&mutex);
  owner = BRJ_DEV_FREE;
  pthread_cond_broadcast(&available);
  pthread_mutex_unlock(&mutex);
}

brj_dev_owner_t brj_devlock_owner(void) {
  pthread_mutex_lock(&mutex);
  brj_dev_owner_t snapshot = owner;
  pthread_mutex_unlock(&mutex);
  return snapshot;
}
