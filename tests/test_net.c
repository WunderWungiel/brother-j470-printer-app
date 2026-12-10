// SPDX-License-Identifier: GPL-3.0-or-later
// TCP connection setup and I/O helpers (libbrj/net.c).
#define _POSIX_C_SOURCE 200809L
#include "net.h"
#include "held_resolver.h"
#include "test.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <pthread.h>
#include <poll.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

// A listening socket on 127.0.0.1 with a free port.
static int listen_any(int *port) {
  int fd = socket(AF_INET, SOCK_STREAM, 0);
  struct sockaddr_in a = {0};
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  socklen_t len = sizeof a;
  if (fd < 0 || bind(fd, (struct sockaddr *)&a, sizeof a) != 0 ||
      listen(fd, 4) != 0 || getsockname(fd, (struct sockaddr *)&a, &len) != 0)
    abort();
  *port = ntohs(a.sin_port);
  return fd;
}

static double now_s(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

TEST(net_connect_closed_port) {
  int port;
  close(listen_any(&port)); // the port is now closed
  double t0 = now_s();
  int fd = brj_net_connect("127.0.0.1", port, 5000);
  ASSERT_EQ_INT(fd, -1);
  ASSERT_TRUE(now_s() - t0 < 2.0);
}

TEST(net_connect_bad_name) {
  ASSERT_EQ_INT(brj_net_connect("no-such-host.invalid", 9100, 2000), -1);
}

typedef struct {
  int lfd;
  unsigned char *got;
  size_t n, cap;
} sink_t;

static void *sink_main(void *arg) {
  sink_t *k = arg;
  int c = accept(k->lfd, NULL, NULL);
  if (c < 0)
    return NULL;
  for (;;) {
    if (k->n == k->cap)
      break;
    ssize_t r = read(c, k->got + k->n, k->cap - k->n);
    if (r <= 0)
      break;
    k->n += (size_t)r;
  }
  // Read to EOF so nothing is left unread.
  unsigned char extra[256];
  while (read(c, extra, sizeof extra) > 0)
    k->n++;
  close(c);
  return NULL;
}

TEST(net_roundtrip) {
  enum { N = 1 << 20 };
  sink_t k = {0};
  int port;
  k.lfd = listen_any(&port);
  k.cap = N + 1;
  k.got = malloc(k.cap);
  unsigned char *data = malloc(N);
  for (size_t i = 0; i < N; i++)
    data[i] = (unsigned char)(i * 131 + (i >> 9));
  pthread_t th;
  pthread_create(&th, NULL, sink_main, &k);

  int fd = brj_net_connect("127.0.0.1", port, 5000);
  ASSERT_TRUE(fd >= 0);
  ASSERT_TRUE(brj_net_write_all(fd, data, N, 5000, NULL, NULL));
  close(fd);
  pthread_join(th, NULL);
  close(k.lfd);
  ASSERT_EQ_INT(k.n, N);
  ASSERT_TRUE(memcmp(k.got, data, N) == 0);
  free(k.got);
  free(data);
}

// --- brj_net_read_some ---

typedef struct {
  int lfd;
  int hold_ms; // keep the connection open (silent) this long, then close
} peer_t;

static void *peer_main(void *arg) {
  peer_t *p = arg;
  int c = accept(p->lfd, NULL, NULL);
  if (c < 0)
    return NULL;
  struct timespec ts = {p->hold_ms / 1000, (long)(p->hold_ms % 1000) * 1000000L};
  nanosleep(&ts, NULL);
  close(c);
  return NULL;
}

static bool flag_set(void *ctx) { return *(volatile bool *)ctx; }

static void read_some_case(int hold_ms, int timeout_ms, bool cancel, ssize_t want_r,
                           int want_errno, double max_s) {
  peer_t p = {0, hold_ms};
  int port;
  p.lfd = listen_any(&port);
  pthread_t th;
  pthread_create(&th, NULL, peer_main, &p);
  int fd = brj_net_connect("127.0.0.1", port, 5000);
  ASSERT_TRUE(fd >= 0);
  volatile bool flag = cancel;
  unsigned char buf[16];
  double t0 = now_s();
  errno = 0;
  ssize_t r = brj_net_read_some(fd, buf, sizeof buf, timeout_ms, flag_set, (void *)&flag);
  int e = errno;
  double dt = now_s() - t0;
  close(fd);
  pthread_join(th, NULL);
  close(p.lfd);
  ASSERT_EQ_INT(r, want_r);
  if (want_r < 0)
    ASSERT_EQ_INT(e, want_errno);
  ASSERT_TRUE(dt < max_s);
}

TEST(net_read_some_eof) { read_some_case(0, 5000, false, 0, 0, 2.0); }
TEST(net_read_some_timeout) { read_some_case(1500, 300, false, -1, ETIMEDOUT, 1.0); }
TEST(net_read_some_cancel) { read_some_case(1500, 5000, true, -1, ECANCELED, 0.5); }

TEST(net_read_some_data) {
  int port;
  int lfd = listen_any(&port);
  int fd = brj_net_connect("127.0.0.1", port, 5000);
  ASSERT_TRUE(fd >= 0);
  int c = accept(lfd, NULL, NULL);
  ASSERT_TRUE(write(c, "hello", 5) == 5);
  unsigned char buf[16];
  ssize_t r = brj_net_read_some(fd, buf, sizeof buf, 2000, NULL, NULL);
  ASSERT_EQ_INT(r, 5);
  ASSERT_TRUE(memcmp(buf, "hello", 5) == 0);
  close(c);
  close(fd);
  close(lfd);
}

// Simulate two addresses with staggered dial failures. Only these synthetic
// addresses use the fake poll path. The other cases use real loopback sockets.
static struct sockaddr_in dial_addr[2] = {{.sin_family = AF_INET}, {.sin_family = AF_INET}};
static struct addrinfo dial_addresses[2] = {
  {.ai_family = AF_INET, .ai_socktype = SOCK_STREAM, .ai_addrlen = sizeof dial_addr[0],
   .ai_addr = (struct sockaddr *)&dial_addr[0], .ai_next = &dial_addresses[1]},
  {.ai_family = AF_INET, .ai_socktype = SOCK_STREAM, .ai_addrlen = sizeof dial_addr[0],
   .ai_addr = (struct sockaddr *)&dial_addr[1]},
};
static atomic_int dial_count;
static _Thread_local double dial_failure;
static _Thread_local bool dial_refused;

int __wrap_getaddrinfo(const char *node, const char *service,
                       const struct addrinfo *hints, struct addrinfo **result) {
  if (node && strcmp(node, "multiple-addresses.invalid") == 0) {
    *result = dial_addresses;
    return 0;
  }
  return held_getaddrinfo(node, service, hints, result, true);
}

void __real_freeaddrinfo(struct addrinfo *);
void __wrap_freeaddrinfo(struct addrinfo *result) {
  if (result != dial_addresses)
    __real_freeaddrinfo(result);
}

int __real_connect(int, const struct sockaddr *, socklen_t);
int __wrap_connect(int fd, const struct sockaddr *addr, socklen_t len) {
  if (addr != (struct sockaddr *)&dial_addr[0] && addr != (struct sockaddr *)&dial_addr[1])
    return __real_connect(fd, addr, len);
  atomic_fetch_add(&dial_count, 1);
  // The second address would stall for roughly another full attempt.
  dial_failure = now_s() + (addr == (struct sockaddr *)&dial_addr[0] ? 0.165 : 0.5);
  errno = EINPROGRESS;
  return -1;
}

int __real_poll(struct pollfd *, nfds_t, int);
int __wrap_poll(struct pollfd *fds, nfds_t count, int timeout) {
  if (!dial_failure)
    return __real_poll(fds, count, timeout);
  int until_failure = (int)((dial_failure - now_s()) * 1000);
  if (until_failure < 0)
    until_failure = 0;
  int wait = timeout < until_failure ? timeout : until_failure;
  nanosleep(&(struct timespec){.tv_nsec = wait * 1000000L}, NULL);
  if (timeout < until_failure)
    return 0;
  dial_failure = 0.0;
  dial_refused = true;
  fds[0].revents = POLLOUT | POLLERR;
  return 1;
}

int __real_getsockopt(int, int, int, void *, socklen_t *);
int __wrap_getsockopt(int fd, int level, int option, void *val, socklen_t *len) {
  if (!dial_refused)
    return __real_getsockopt(fd, level, option, val, len);
  dial_refused = false;
  *(int *)val = ECONNREFUSED;
  return 0;
}

typedef struct {
  int port, fd, error;
  atomic_bool done;
  atomic_bool *cancel;
} held_attempt_t;

static bool cancel_held_attempt(void *arg) {
  return atomic_load((atomic_bool *)arg);
}

static void *held_attempt_main(void *arg) {
  held_attempt_t *a = arg;
  a->fd = brj_net_connect_cancelable(HELD_HOST, a->port, 5000, cancel_held_attempt, a->cancel);
  a->error = errno;
  if (a->fd >= 0)
    close(a->fd);
  atomic_store(&a->done, true);
  return NULL;
}

static bool reject_worker_creation;

int __real_pthread_create(pthread_t *, const pthread_attr_t *, void *(*)(void *), void *);
int __wrap_pthread_create(pthread_t *thread, const pthread_attr_t *attr,
                          void *(*run)(void *), void *arg) {
  if (reject_worker_creation)
    return EAGAIN;
  return __real_pthread_create(thread, attr, run, arg);
}

TEST(net_abandoned_resolution_slots_stay_reserved_until_worker_exit) {
  enum { SLOTS = 8 };
  held_attempt_t attempts[SLOTS] = {0};
  pthread_t threads[SLOTS];
  atomic_bool cancel = false;
  int port;
  int listener = listen_any(&port);

  // A failed worker creation must leave all eight slots available below.
  reject_worker_creation = true;
  int failed = brj_net_connect_cancelable("127.0.0.1", port, 250, NULL, NULL);
  int create_error = errno;
  reject_worker_creation = false;
  if (failed >= 0)
    close(failed);

  hold_resolver();
  for (int i = 0; i < SLOTS; i++) {
    attempts[i].port = port;
    attempts[i].cancel = &cancel;
    if (pthread_create(&threads[i], NULL, held_attempt_main, &attempts[i]) != 0)
      abort();
  }
  bool entered = wait_for_resolvers(SLOTS);
  atomic_store(&cancel, true);
  bool returned = true;
  for (int i = 0; i < SLOTS; i++)
    returned = wait_for_flag(&attempts[i].done, 800) && returned;
  double start = now_s();
  int excess = brj_net_connect_cancelable("127.0.0.1", port, 250, NULL, NULL);
  int error = errno;
  double elapsed = now_s() - start;
  if (excess >= 0)
    close(excess);
  release_resolver();
  for (int i = 0; i < SLOTS; i++)
    pthread_join(threads[i], NULL);

  int fd;
  double until = now_s() + 1.0;
  do {
    fd = brj_net_connect_cancelable("127.0.0.1", port, 250, NULL, NULL);
    if (fd >= 0 || errno != EAGAIN)
      break;
    nanosleep(&(struct timespec){.tv_nsec = 5000000L}, NULL);
  } while (now_s() < until);
  if (fd >= 0)
    close(fd);
  close(listener);

  ASSERT_EQ_INT(failed, -1);
  ASSERT_EQ_INT(create_error, EAGAIN);
  ASSERT_TRUE(entered);
  ASSERT_TRUE(returned);
  ASSERT_EQ_INT(excess, -1);
  ASSERT_EQ_INT(error, EAGAIN);
  ASSERT_TRUE(elapsed < 0.2);
  for (int i = 0; i < SLOTS; i++) {
    ASSERT_EQ_INT(attempts[i].fd, -1);
    ASSERT_EQ_INT(attempts[i].error, ECANCELED);
  }
  ASSERT_TRUE(fd >= 0);
}

TEST(net_addresses_share_one_deadline) {
  double start = now_s();
  int fd = brj_net_connect_cancelable("multiple-addresses.invalid", 9100, 250, NULL, NULL);
  int error = errno;
  double elapsed = now_s() - start;
  if (fd >= 0)
    close(fd);
  ASSERT_EQ_INT(fd, -1);
  ASSERT_EQ_INT(error, ETIMEDOUT);
  ASSERT_EQ_INT(atomic_load(&dial_count), 2);
  ASSERT_TRUE(elapsed >= 0.20 && elapsed < 0.38);
}

RUN_TESTS()
