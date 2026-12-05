// Raw TCP helpers (Phase 2 plan Task 6).
#define _POSIX_C_SOURCE 200809L
#include "net.h"
#include "test.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <pthread.h>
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

RUN_TESTS()
