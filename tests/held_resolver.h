// SPDX-License-Identifier: GPL-3.0-or-later
// Link with --wrap=getaddrinfo. Only the test name enters the gate.
#ifndef BRJ_TEST_HELD_RESOLVER_H
#define BRJ_TEST_HELD_RESOLVER_H

#include <netdb.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdatomic.h>
#include <string.h>
#include <time.h>

#define HELD_HOST "held-resolver.invalid"

static pthread_mutex_t resolver_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t resolver_changed = PTHREAD_COND_INITIALIZER;
static bool resolver_held;
static int resolver_active, resolver_entered;

static void hold_resolver(void) {
  pthread_mutex_lock(&resolver_lock);
  resolver_held = true;
  resolver_entered = 0;
  pthread_mutex_unlock(&resolver_lock);
}

static inline bool wait_for_resolvers(int count) {
  struct timespec until;
  clock_gettime(CLOCK_REALTIME, &until);
  until.tv_sec += 2;
  pthread_mutex_lock(&resolver_lock);
  while (resolver_entered < count)
    if (pthread_cond_timedwait(&resolver_changed, &resolver_lock, &until) != 0)
      break;
  bool entered = resolver_entered >= count;
  pthread_mutex_unlock(&resolver_lock);
  return entered;
}

static void release_resolver(void) {
  pthread_mutex_lock(&resolver_lock);
  resolver_held = false;
  pthread_cond_broadcast(&resolver_changed);
  while (resolver_active)
    pthread_cond_wait(&resolver_changed, &resolver_lock);
  pthread_mutex_unlock(&resolver_lock);
}

static bool wait_for_flag(const atomic_bool *flag, int ms) {
  for (int i = 0; i < ms && !atomic_load(flag); i += 5)
    nanosleep(&(struct timespec){.tv_nsec = 5000000L}, NULL);
  return atomic_load(flag);
}

int __real_getaddrinfo(const char *, const char *, const struct addrinfo *,
                       struct addrinfo **);

static int held_getaddrinfo(const char *node, const char *service,
                            const struct addrinfo *hints, struct addrinfo **result,
                            bool resolves) {
  if (node && strcmp(node, HELD_HOST) == 0) {
    pthread_mutex_lock(&resolver_lock);
    resolver_active++;
    resolver_entered++;
    pthread_cond_broadcast(&resolver_changed);
    while (resolver_held)
      pthread_cond_wait(&resolver_changed, &resolver_lock);
    resolver_active--;
    pthread_cond_broadcast(&resolver_changed);
    pthread_mutex_unlock(&resolver_lock);
    if (!resolves)
      return EAI_NONAME;
    node = "127.0.0.1";
  }
  return __real_getaddrinfo(node, service, hints, result);
}

#endif
