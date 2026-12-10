// SPDX-License-Identifier: GPL-3.0-or-later
#define _POSIX_C_SOURCE 200809L
#include "net.h"

#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define WAIT_SLICE_MS 250 // blocked I/O and IPP cancellation checks
#define CONNECT_SLICE_MS 50
#define RAW_ATTEMPT_LIMIT 8

typedef struct {
  int fd, error;
  http_t *http;
} connection_t;

typedef struct {
  pthread_mutex_t lock;
  pthread_cond_t ready;
  char *host;
  int port, timeout_ms;
  long long deadline_ms; // raw setup deadline, zero for IPP or nonpositive timeouts
  bool ipp, done, abandoned;
  connection_t result;
} connect_attempt_t;

static atomic_int raw_attempts;

static long long now_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

// Waits for events on fd until deadline_ms. 1 ready, 0 timeout, -1 error.
static int wait_fd(int fd, short events, long long deadline_ms) {
  for (;;) {
    long long left = deadline_ms - now_ms();
    if (left < 0)
      left = 0;
    struct pollfd p = {fd, events, 0};
    int r = poll(&p, 1, (int)left);
    if (r < 0 && errno == EINTR)
      continue;
    return r < 0 ? -1 : r;
  }
}

// Only the worker touches a dial socket. It checks the attempt state between
// waits so abandonment can close the socket without sharing its descriptor.
static int raw_stop_locked(const connect_attempt_t *a) {
  if (a->abandoned)
    return ECANCELED;
  if (a->deadline_ms && now_ms() >= a->deadline_ms)
    return ETIMEDOUT;
  return 0;
}

static int raw_stop(connect_attempt_t *a) {
  if (!a)
    return 0;
  pthread_mutex_lock(&a->lock);
  int error = raw_stop_locked(a);
  pthread_mutex_unlock(&a->lock);
  return error;
}

static int wait_connect(int fd, int timeout_ms, connect_attempt_t *a) {
  long long deadline = a && a->deadline_ms ? a->deadline_ms : now_ms() + timeout_ms;
  if (!a)
    return wait_fd(fd, POLLOUT, deadline);
  for (;;) {
    int error = raw_stop(a);
    if (error) {
      errno = error;
      return -1;
    }
    long long until = now_ms() + CONNECT_SLICE_MS;
    int r = wait_fd(fd, POLLOUT, until < deadline ? until : deadline);
    if (r != 0 || until >= deadline)
      return r;
  }
}

static int connect_one(const struct addrinfo *ai, int timeout_ms, connect_attempt_t *a) {
  int fd = socket(ai->ai_family, ai->ai_socktype | SOCK_CLOEXEC, ai->ai_protocol);
  if (fd < 0)
    return -1;
  int fl = fcntl(fd, F_GETFL);
  if (fl < 0 || fcntl(fd, F_SETFL, fl | O_NONBLOCK) < 0)
    goto fail;
  if (connect(fd, ai->ai_addr, ai->ai_addrlen) == 0)
    return fd;
  if (errno != EINPROGRESS)
    goto fail;
  int r = wait_connect(fd, timeout_ms, a);
  if (r == 0) {
    errno = ETIMEDOUT;
    goto fail;
  }
  int soerr = 0;
  socklen_t len = sizeof soerr;
  if (r < 0 || getsockopt(fd, SOL_SOCKET, SO_ERROR, &soerr, &len) != 0)
    goto fail;
  if (soerr) {
    errno = soerr;
    goto fail;
  }
  return fd;
fail:;
  int e = errno;
  close(fd);
  errno = e;
  return -1;
}

static int connect_raw(const char *host, int port, int timeout_ms, connect_attempt_t *a) {
  if (!host || port <= 0 || port > 65535) {
    errno = EINVAL;
    return -1;
  }
  int err = raw_stop(a);
  if (err) {
    errno = err;
    return -1;
  }
  char svc[8];
  snprintf(svc, sizeof svc, "%d", port);
  struct addrinfo hints = {0}, *res = NULL;
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  hints.ai_flags = AI_NUMERICSERV | AI_ADDRCONFIG;
  if (getaddrinfo(host, svc, &hints, &res) != 0 || !res) {
    errno = EHOSTUNREACH;
    return -1;
  }
  int fd = -1;
  for (const struct addrinfo *ai = res; ai && fd < 0; ai = ai->ai_next) {
    err = raw_stop(a);
    if (err)
      break;
    fd = connect_one(ai, timeout_ms, a);
    if (fd < 0)
      err = errno;
  }
  freeaddrinfo(res);
  if (fd < 0)
    errno = err;
  return fd;
}

int brj_net_connect(const char *host, int port, int timeout_ms) {
  return connect_raw(host, port, timeout_ms, NULL);
}

static connection_t connect_ipp(const char *host, int port, int timeout_ms) {
  errno = 0;
  http_t *http = httpConnect2(host, port, NULL, AF_UNSPEC,
                              HTTP_ENCRYPTION_IF_REQUESTED, 1, timeout_ms, NULL);
  return (connection_t){.fd = -1, .http = http,
                        .error = http ? 0 : (errno ? errno : EHOSTUNREACH)};
}

static void connect_attempt_free(connect_attempt_t *a) {
  pthread_cond_destroy(&a->ready);
  pthread_mutex_destroy(&a->lock);
  free(a->host);
  free(a);
}

static void discard_connection(connection_t c) {
  if (c.http)
    httpClose(c.http);
  if (c.fd >= 0)
    close(c.fd);
}

static void *connect_worker(void *arg) {
  connect_attempt_t *a = arg;
  bool raw = !a->ipp;
  connection_t c = {.fd = -1};
  if (raw) {
    c.fd = connect_raw(a->host, a->port, a->timeout_ms, a);
    if (c.fd < 0)
      c.error = errno;
  } else {
    c = connect_ipp(a->host, a->port, a->timeout_ms);
  }

  pthread_mutex_lock(&a->lock);
  if (a->abandoned) {
    pthread_mutex_unlock(&a->lock);
    discard_connection(c);
    connect_attempt_free(a);
    if (raw)
      atomic_fetch_sub(&raw_attempts, 1);
  } else {
    // Publish only results that completed within the raw attempt budget.
    int error = raw_stop_locked(a);
    if (error) {
      discard_connection(c);
      c = (connection_t){.fd = -1, .error = error};
    }
    a->result = c;
    a->done = true;
    if (raw)
      atomic_fetch_sub(&raw_attempts, 1);
    pthread_cond_signal(&a->ready);
    pthread_mutex_unlock(&a->lock);
  }
  return NULL;
}

static connect_attempt_t *start_connect(const char *host, int port, int timeout_ms,
                                        bool ipp, long long deadline_ms, int *error) {
  connect_attempt_t *a = calloc(1, sizeof *a);
  *error = ENOMEM;
  if (!a)
    return NULL;
  a->host = strdup(host);
  if (!a->host)
    goto free_attempt;
  a->port = port;
  a->timeout_ms = timeout_ms;
  a->ipp = ipp;
  a->deadline_ms = deadline_ms;
  if ((*error = pthread_mutex_init(&a->lock, NULL)) != 0)
    goto free_attempt;
  pthread_condattr_t attr;
  if ((*error = pthread_condattr_init(&attr)) != 0)
    goto destroy_lock;
  *error = pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
  if (*error == 0)
    *error = pthread_cond_init(&a->ready, &attr);
  pthread_condattr_destroy(&attr);
  if (*error != 0)
    goto destroy_lock;
  pthread_t thread;
  if ((*error = pthread_create(&thread, NULL, connect_worker, a)) == 0) {
    pthread_detach(thread);
    return a;
  }
  pthread_cond_destroy(&a->ready);
destroy_lock:
  pthread_mutex_destroy(&a->lock);
free_attempt:
  free(a->host);
  free(a);
  return NULL;
}

static connection_t connect_cancelable(const char *host, int port, int timeout_ms,
                                         bool ipp, bool (*canceled)(void *),
                                         void *ctx) {
  if (!host || (!ipp && (port <= 0 || port > 65535)))
    return (connection_t){.fd = -1, .error = EINVAL};
  long long deadline = !ipp && timeout_ms > 0 ? now_ms() + timeout_ms : 0;
  if (ipp && !canceled)
    return connect_ipp(host, port, timeout_ms);
  if (canceled && canceled(ctx))
    return (connection_t){.fd = -1, .error = ECANCELED};

  // Neither resolver accepts our cancellation callback. The worker keeps
  // only private attempt state, and a raw slot covers its entire lifetime.
  if (!ipp) {
    int count = atomic_load(&raw_attempts);
    do {
      if (count >= RAW_ATTEMPT_LIMIT)
        return (connection_t){.fd = -1, .error = EAGAIN};
    } while (!atomic_compare_exchange_weak(&raw_attempts, &count, count + 1));
  }
  connection_t c = {.fd = -1};
  connect_attempt_t *a = start_connect(host, port, timeout_ms, ipp, deadline, &c.error);
  if (!a) {
    if (!ipp)
      atomic_fetch_sub(&raw_attempts, 1);
    return c;
  }

  pthread_mutex_lock(&a->lock);
  while (!a->done) {
    if (canceled && canceled(ctx))
      c.error = ECANCELED;
    else if (deadline && now_ms() >= deadline)
      c.error = ETIMEDOUT;
    if (c.error) {
      a->abandoned = true;
      pthread_mutex_unlock(&a->lock);
      return c;
    }

    long long until = deadline;
    if (canceled) {
      long long next_check = now_ms() + (ipp ? WAIT_SLICE_MS : CONNECT_SLICE_MS);
      if (!until || next_check < until)
        until = next_check;
    }
    if (until) {
      struct timespec wake = {until / 1000, (until % 1000) * 1000000L};
      pthread_cond_timedwait(&a->ready, &a->lock, &wake);
    } else {
      pthread_cond_wait(&a->ready, &a->lock);
    }
  }
  c = a->result;
  pthread_mutex_unlock(&a->lock);
  connect_attempt_free(a);
  if (canceled && canceled(ctx)) {
    discard_connection(c);
    return (connection_t){.fd = -1, .error = ECANCELED};
  }
  return c;
}

int brj_net_connect_cancelable(const char *host, int port, int timeout_ms,
                               bool (*canceled)(void *), void *ctx) {
  connection_t c = connect_cancelable(host, port, timeout_ms, false, canceled, ctx);
  errno = c.error;
  return c.fd;
}

http_t *brj_net_connect_ipp(const char *host, int port, int timeout_ms,
                            bool (*canceled)(void *), void *ctx) {
  connection_t c = connect_cancelable(host, port, timeout_ms, true, canceled, ctx);
  errno = c.error;
  return c.http;
}

bool brj_net_write_all(int fd, const void *buf, size_t len, int timeout_ms,
                       bool (*canceled)(void *ctx), void *ctx) {
  const unsigned char *p = buf;
  long long deadline = now_ms() + timeout_ms;
  while (len > 0) {
    ssize_t n = send(fd, p, len, MSG_NOSIGNAL);
    if (n > 0) {
      p += n;
      len -= (size_t)n;
      deadline = now_ms() + timeout_ms; // the limit is on a stall, not the job
      continue;
    }
    if (n < 0 && errno == EINTR)
      continue;
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
      // Wait in short slices so a cancel is seen while the device is stalled.
      long long now = now_ms();
      if (now >= deadline) {
        errno = ETIMEDOUT;
        return false;
      }
      long long until = now + WAIT_SLICE_MS < deadline ? now + WAIT_SLICE_MS
                                                       : deadline;
      int r = wait_fd(fd, POLLOUT, until);
      if (r < 0)
        return false;
      if (canceled && canceled(ctx)) {
        errno = ECANCELED;
        return false;
      }
      continue;
    }
    if (n == 0)
      errno = EPIPE;
    return false;
  }
  return true;
}

ssize_t brj_net_read_some(int fd, void *buf, size_t cap, int timeout_ms,
                          bool (*canceled)(void *ctx), void *ctx) {
  long long deadline = now_ms() + timeout_ms;
  for (;;) {
    ssize_t n = recv(fd, buf, cap, MSG_DONTWAIT);
    if (n >= 0)
      return n;
    if (errno == EINTR)
      continue;
    if (errno != EAGAIN && errno != EWOULDBLOCK)
      return -1;
    if (canceled && canceled(ctx)) {
      errno = ECANCELED;
      return -1;
    }
    long long now = now_ms();
    if (now >= deadline) {
      errno = ETIMEDOUT;
      return -1;
    }
    long long until = now + WAIT_SLICE_MS < deadline ? now + WAIT_SLICE_MS : deadline;
    if (wait_fd(fd, POLLIN, until) < 0)
      return -1;
  }
}
