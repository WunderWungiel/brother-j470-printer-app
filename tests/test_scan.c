// SPDX-License-Identifier: GPL-3.0-or-later
// Scan session against an in-process fake device (scan.md §6).
#define _POSIX_C_SOURCE 200809L
#include "brj.h"
#include "blocked_connect.h"
#include "held_resolver.h"
#include "test.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

// --- the fake device ---

#define MAX_REQS 16
#define REQ_MAX 512

typedef struct {
  // script
  const char *greeting[4]; // per connection, "" = silent; the last one set repeats
  int lease_adf, lease_h;
  uint8_t d_reply, s_reply;
  uint8_t stream[8192]; // sent after X
  size_t stream_len;
  size_t close_after;   // nonzero: close after this many stream bytes
  size_t silent_after;  // nonzero: stop sending after this many stream bytes
  // recorded
  int lfd, port;
  atomic_bool stop;
  atomic_int nconn;
  atomic_bool received_x;
  atomic_bool streamed; // the stream (or its first part) was written
  uint8_t req[MAX_REQS][REQ_MAX];
  size_t req_len[MAX_REQS];
  int nreq;
  uint8_t after_x[64]; // bytes received after X (cancel)
  size_t after_x_len;
} fake_t;

static double now_s(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static bool write_full(int fd, const void *p, size_t n) {
  return n == 0 || send(fd, p, n, MSG_NOSIGNAL) == (ssize_t)n;
}

// Reads until the peer closes; records into after_x and answers ESC R with
// 0x83, as the device does.
static void drain(fake_t *f, int c, bool after_x) {
  uint8_t b[256];
  ssize_t r;
  while ((r = read(c, b, sizeof b)) > 0) {
    if (!after_x)
      continue;
    for (ssize_t i = 0; i < r && f->after_x_len < sizeof f->after_x; i++)
      f->after_x[f->after_x_len++] = b[i];
    if (f->after_x_len >= 2 && f->after_x[f->after_x_len - 2] == 0x1b &&
        f->after_x[f->after_x_len - 1] == 'R')
      write_full(c, "\x83", 1);
  }
}

// One request: ESC … 0x80. false on EOF.
static bool read_req(fake_t *f, int c) {
  uint8_t *q = f->req[f->nreq];
  size_t n = 0;
  for (;;) {
    uint8_t b;
    if (read(c, &b, 1) != 1)
      return false;
    if (n < REQ_MAX)
      q[n++] = b;
    if (b == 0x80)
      break;
  }
  f->req_len[f->nreq] = n;
  if (f->nreq < MAX_REQS - 1)
    f->nreq++;
  return true;
}

static void serve(fake_t *f, int c, int idx) {
  // The last scripted greeting repeats for later connections.
  int i = idx < 3 ? idx : 3;
  while (i > 0 && !f->greeting[i])
    i--;
  const char *g = f->greeting[i];
  if (!*g) {
    drain(f, c, false);
    return;
  }
  write_full(c, g, strlen(g));
  if (g[0] == '-') {
    drain(f, c, false);
    return;
  }
  int source = f->lease_adf; // what the lease reports: 1 feeder, 2 glass
  while (read_req(f, c)) {
    const uint8_t *q = f->req[f->nreq - 1];
    if (q[1] == 'Q') {
      uint8_t rep[30] = {0xc1, 0x00, 0x1c};
      write_full(c, rep, sizeof rep);
    } else if (q[1] == 'I') {
      int dpi = 0;
      sscanf((const char *)q + 2, "\nR=%d", &dpi);
      char body[96];
      int n = snprintf(body, sizeof body, "%d,%d,%d,213,%d,%d,%d,", dpi, dpi, source,
                       dpi * 2480 / 300, f->lease_h ? 295 : 0, f->lease_h);
      uint8_t rep[100] = {0x00, (uint8_t)(n + 1), 0};
      memcpy(rep + 3, body, (size_t)n + 1);
      write_full(c, rep, 3 + (size_t)n + 1);
    } else if (q[1] == 'D') {
      write_full(c, &f->d_reply, 1);
    } else if (q[1] == 'S') {
      // The lease then names the source asked for, with or without paper.
      source = memcmp(q + 2, "\nADF", 4) == 0 ? 1 : 2;
      write_full(c, &f->s_reply, 1);
    } else if (q[1] == 'X') {
      atomic_store(&f->received_x, true);
      if (source == 1 && f->lease_adf != 1) { // no document
        write_full(c, "\xc2", 1);
        return;
      }
      size_t n = f->stream_len;
      if (f->close_after && f->close_after < n)
        n = f->close_after;
      if (f->silent_after && f->silent_after < n)
        n = f->silent_after;
      write_full(c, f->stream, n);
      atomic_store(&f->streamed, true);
      if (f->close_after)
        return;
      drain(f, c, true);
      return;
    }
  }
}

static void *fake_main(void *arg) {
  fake_t *f = arg;
  while (!atomic_load(&f->stop)) {
    struct pollfd p = {f->lfd, POLLIN, 0};
    if (poll(&p, 1, 50) <= 0)
      continue;
    int c = accept(f->lfd, NULL, NULL);
    if (c < 0)
      continue;
    int idx = atomic_fetch_add(&f->nconn, 1);
    serve(f, c, idx);
    close(c);
  }
  return NULL;
}

static pthread_t fake_start(fake_t *f) {
  f->lfd = socket(AF_INET, SOCK_STREAM, 0);
  struct sockaddr_in a = {0};
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  socklen_t len = sizeof a;
  if (f->lfd < 0 || bind(f->lfd, (struct sockaddr *)&a, sizeof a) != 0 ||
      listen(f->lfd, 4) != 0 || getsockname(f->lfd, (struct sockaddr *)&a, &len) != 0)
    abort();
  f->port = ntohs(a.sin_port);
  pthread_t th;
  pthread_create(&th, NULL, fake_main, f);
  return th;
}

static void fake_stop(fake_t *f, pthread_t th) {
  atomic_store(&f->stop, true);
  pthread_join(th, NULL);
  close(f->lfd);
}

static fake_t *fake_new(void) {
  fake_t *f = calloc(1, sizeof *f);
  f->greeting[0] = "+OK 200\r\n";
  f->lease_adf = 2;
  f->lease_h = 3484;
  f->d_reply = 0xc2;
  f->s_reply = 0x80;
  return f;
}

// --- stream builders ---

static void put(fake_t *f, const void *p, size_t n) {
  memcpy(f->stream + f->stream_len, p, n);
  f->stream_len += n;
}

static void put_data(fake_t *f, uint8_t id, unsigned page, const void *p, size_t n) {
  uint8_t h[12] = {id, 0x07, 0x00, (uint8_t)page, (uint8_t)(page >> 8), 0x84,
                   0, 0, 0, 0, (uint8_t)n, (uint8_t)(n >> 8)};
  put(f, h, sizeof h);
  put(f, p, n);
}

static void put_row(fake_t *f, unsigned page, size_t n, uint8_t v) {
  uint8_t h[12] = {0x40, 0x07, 0x00, (uint8_t)page, (uint8_t)(page >> 8), 0x84,
                   0, 0, 0, 0, (uint8_t)n, (uint8_t)(n >> 8)};
  put(f, h, sizeof h);
  for (size_t i = 0; i < n; i++)
    f->stream[f->stream_len++] = v;
}

static void put_page_end(fake_t *f, unsigned page) {
  uint8_t h[10] = {0x82, 0x07, 0x00, (uint8_t)page, (uint8_t)(page >> 8), 0x84, 0, 0, 0, 0};
  put(f, h, sizeof h);
}

static void put_session_end(fake_t *f) { put(f, "\x80", 1); }

// --- the client side ---

typedef struct {
  int pages;
  unsigned number[8], height[8], width[8];
  bool adf[8];
  bool ok; // what on_page returns
} pages_t;

static bool on_page(void *ctx, const brj_scan_page_t *pg) {
  pages_t *p = ctx;
  if (p->pages < 8) {
    p->number[p->pages] = pg->number;
    p->height[p->pages] = pg->height;
    p->width[p->pages] = pg->width;
    p->adf[p->pages] = pg->from_adf;
  }
  p->pages++;
  return p->ok;
}

typedef struct {
  brj_scan_result_t r;
  char err[256];
  double secs;
} run_t;

static run_t run(fake_t *f, const brj_scan_request_t *rq, brj_scan_opts_t *o, pages_t *pg) {
  pthread_t th = fake_start(f);
  o->port = f->port;
  run_t res = {0};
  double t0 = now_s();
  res.r = brj_scan_run(brj_model_j470dw(), "127.0.0.1", o, rq, on_page, pg, res.err,
                       sizeof res.err);
  res.secs = now_s() - t0;
  fake_stop(f, th);
  return res;
}

static brj_scan_request_t grey_rq(brj_scan_source_t src) {
  brj_scan_request_t rq;
  brj_scan_request_default(&rq);
  rq.source = src;
  rq.mode = BRJ_SCAN_GRAY;
  return rq;
}

// A 16×4 px box at 300 dpi.
static const brj_scan_area_t SMALL = {1000, 1000, 100, 35};

static bool req_is(const fake_t *f, int i, const uint8_t *want, size_t n) {
  return i < f->nreq && f->req_len[i] == n && memcmp(f->req[i], want, n) == 0;
}

static bool saw_x(const fake_t *f) {
  for (int i = 0; i < f->nreq; i++)
    if (f->req[i][1] == 'X')
      return true;
  return false;
}

typedef struct {
  fake_t *fake;
  int calls;
  bool from_adf, saw_x;
} started_t;

static void on_started(void *ctx, bool from_adf) {
  started_t *started = ctx;
  started->calls++;
  started->from_adf = from_adf;
  started->saw_x = atomic_load(&started->fake->received_x);
}

static brj_scan_opts_t started_opts(started_t *started) {
  brj_scan_opts_t o;
  brj_scan_opts_default(&o);
  o.on_started = on_started;
  o.started_ctx = started;
  return o;
}

// --- tests ---

TEST(scan_on_started_called_once_before_x) {
  fake_t *f = fake_new();
  put_row(f, 1, 16, 0);
  put_page_end(f, 1);
  put_session_end(f);
  brj_scan_request_t rq = grey_rq(BRJ_SCAN_SRC_FLATBED);
  rq.area = SMALL;
  started_t started = {.fake = f};
  brj_scan_opts_t o = started_opts(&started);
  pages_t pg = {.ok = true};
  ASSERT_EQ_INT(run(f, &rq, &o, &pg).r, BRJ_SCAN_OK);
  ASSERT_EQ_INT(pg.pages, 1);
  ASSERT_EQ_INT(started.calls, 1);
  ASSERT_TRUE(!started.from_adf && !started.saw_x && saw_x(f));
  free(f);
}

static bool canceled_at_start(void *ctx) {
  return ((started_t *)ctx)->calls > 0;
}

TEST(scan_on_started_can_cancel_before_x) {
  fake_t *f = fake_new();
  put_session_end(f);
  brj_scan_request_t rq = grey_rq(BRJ_SCAN_SRC_FLATBED);
  started_t started = {.fake = f};
  brj_scan_opts_t o = started_opts(&started);
  o.canceled = canceled_at_start;
  o.cancel_ctx = &started;
  pages_t pg = {.ok = true};
  run_t r = run(f, &rq, &o, &pg);
  ASSERT_EQ_INT(started.calls, 1);
  ASSERT_TRUE(!saw_x(f));
  ASSERT_EQ_INT(r.r, BRJ_SCAN_ERR_CANCELED);
  free(f);
}

TEST(scan_on_started_adf) {
  fake_t *f = fake_new();
  f->lease_adf = 1;
  for (unsigned page = 1; page <= 2; page++) {
    put_row(f, page, 16, 0);
    put_page_end(f, page);
  }
  put_session_end(f);
  brj_scan_request_t rq = grey_rq(BRJ_SCAN_SRC_ADF);
  started_t started = {.fake = f};
  brj_scan_opts_t o = started_opts(&started);
  pages_t pg = {.ok = true};
  ASSERT_EQ_INT(run(f, &rq, &o, &pg).r, BRJ_SCAN_OK);
  ASSERT_EQ_INT(pg.pages, 2);
  ASSERT_EQ_INT(started.calls, 1);
  ASSERT_TRUE(started.from_adf);
  free(f);
}

TEST(scan_on_started_not_called_on_early_failure) {
  const brj_scan_result_t errors[] = {
    BRJ_SCAN_ERR_BUSY, BRJ_SCAN_ERR_FEEDER_EMPTY, BRJ_SCAN_ERR_FEEDER_LOADED
  };
  for (unsigned i = 0; i < sizeof errors / sizeof errors[0]; i++) {
    fake_t *f = fake_new();
    if (i == 0)
      f->greeting[0] = "-NG 401\r\n";
    if (i == 2)
      f->lease_adf = 1;
    brj_scan_request_t rq = grey_rq(i == 1 ? BRJ_SCAN_SRC_ADF : BRJ_SCAN_SRC_FLATBED);
    started_t started = {.fake = f};
    brj_scan_opts_t o = started_opts(&started);
    pages_t pg = {.ok = true};
    ASSERT_EQ_INT(run(f, &rq, &o, &pg).r, errors[i]);
    ASSERT_EQ_INT(started.calls, 0);
    ASSERT_TRUE(!saw_x(f));
    free(f);
  }
}

TEST(scan_probe_reports_feeder) {
  for (int adf = 1; adf <= 2; adf++) {
    fake_t *f = fake_new();
    f->lease_adf = adf;
    pthread_t th = fake_start(f);
    brj_scan_opts_t o;
    brj_scan_opts_default(&o);
    o.port = f->port;
    bool loaded = adf != 1;
    char err[128];
    brj_scan_result_t r = brj_scan_probe(brj_model_j470dw(), "127.0.0.1", &o, &loaded,
                                        err, sizeof err);
    fake_stop(f, th);
    ASSERT_EQ_INT(r, BRJ_SCAN_OK);
    ASSERT_EQ_INT(loaded, adf == 1);
    ASSERT_EQ_INT(atomic_load(&f->nconn), 1);
    ASSERT_EQ_INT(f->nreq, 1);
    uint8_t want[256];
    size_t n = brj_scan_req_lease(want, sizeof want, 300, BRJ_SCAN_COLOR);
    ASSERT_TRUE(req_is(f, 0, want, n));
    free(f);
  }
}

TEST(scan_probe_busy) {
  fake_t *f = fake_new();
  f->greeting[0] = "-NG 401\r\n";
  pthread_t th = fake_start(f);
  brj_scan_opts_t o;
  brj_scan_opts_default(&o);
  o.port = f->port;
  bool loaded = false;
  char err[128];
  brj_scan_result_t r = brj_scan_probe(brj_model_j470dw(), "127.0.0.1", &o, &loaded,
                                      err, sizeof err);
  fake_stop(f, th);
  ASSERT_EQ_INT(r, BRJ_SCAN_ERR_BUSY);
  ASSERT_EQ_INT(f->nreq, 0);
  free(f);
}

TEST(scan_probe_connect_error) {
  fake_t *f = fake_new();
  pthread_t th = fake_start(f);
  fake_stop(f, th);
  brj_scan_opts_t o;
  brj_scan_opts_default(&o);
  o.port = f->port;
  free(f);
  bool loaded = false;
  char err[128];
  double start = now_s();
  ASSERT_EQ_INT(brj_scan_probe(brj_model_j470dw(), "127.0.0.1", &o, &loaded, err,
                               sizeof err), BRJ_SCAN_ERR_CONNECT);
  ASSERT_TRUE(now_s() - start < 0.8);
}


TEST(scan_flatbed_grey_ok) {
  fake_t *f = fake_new();
  for (int i = 0; i < 4; i++)
    put_row(f, 1, 2, (uint8_t)(i * 10));
  put_page_end(f, 1);
  put_session_end(f);
  brj_scan_request_t rq = grey_rq(BRJ_SCAN_SRC_FLATBED);
  rq.area = SMALL;
  brj_scan_opts_t o;
  brj_scan_opts_default(&o);
  pages_t pg = {.ok = true};
  run_t r = run(f, &rq, &o, &pg);
  ASSERT_EQ_INT(r.r, BRJ_SCAN_OK);
  ASSERT_EQ_INT(pg.pages, 1);
  ASSERT_EQ_INT(pg.height[0], 4);
  ASSERT_EQ_INT(pg.width[0], 16);
  ASSERT_TRUE(!pg.adf[0]);

  uint8_t b[256];
  size_t n;
  ASSERT_EQ_INT(f->nreq, 4);
  n = brj_scan_req_query(b, sizeof b);
  ASSERT_TRUE(req_is(f, 0, b, n));
  n = brj_scan_req_lease(b, sizeof b, 300, BRJ_SCAN_GRAY);
  ASSERT_TRUE(req_is(f, 1, b, n));
  n = brj_scan_req_adf_probe(b, sizeof b);
  ASSERT_TRUE(req_is(f, 2, b, n));
  brj_scan_px_area_t a;
  char err[64];
  ASSERT_TRUE(brj_scan_area_to_px(brj_model_j470dw()->scan, 300, &SMALL, 3484, &a, err,
                                  sizeof err));
  ASSERT_EQ_INT(a.x2 - a.x1, 16);
  ASSERT_EQ_INT(a.y2 - a.y1, 4);
  n = brj_scan_req_start(b, sizeof b, 300, BRJ_SCAN_GRAY, 50, 50, &a);
  ASSERT_TRUE(req_is(f, 3, b, n));
  ASSERT_EQ_INT(atomic_load(&f->nconn), 2);
  free(f);
}

TEST(scan_adf_two_pages) {
  fake_t *f = fake_new();
  f->lease_adf = 1;
  f->lease_h = 0;
  for (unsigned p = 1; p <= 2; p++) {
    for (int i = 0; i < 3; i++)
      put_row(f, p, 16, 0x80);
    put_page_end(f, p);
  }
  put_session_end(f);
  brj_scan_request_t rq = grey_rq(BRJ_SCAN_SRC_ADF);
  brj_scan_opts_t o;
  brj_scan_opts_default(&o);
  pages_t pg = {.ok = true};
  run_t r = run(f, &rq, &o, &pg);
  ASSERT_EQ_INT(r.r, BRJ_SCAN_OK);
  ASSERT_EQ_INT(pg.pages, 2);
  ASSERT_EQ_INT(pg.number[0], 1);
  ASSERT_EQ_INT(pg.number[1], 2);
  ASSERT_TRUE(pg.adf[0] && pg.adf[1]);
  ASSERT_EQ_INT(pg.height[0], 3);
  ASSERT_EQ_INT(f->nreq, 3); // Q, I, X: no D
  ASSERT_EQ_INT(f->req[2][1], 'X');
  uint8_t b[256];
  brj_scan_px_area_t a = {0, 0, 2480, 4175};
  size_t n = brj_scan_req_start(b, sizeof b, 300, BRJ_SCAN_GRAY, 50, 50, &a);
  ASSERT_TRUE(req_is(f, 2, b, n));
  free(f);
}

TEST(scan_flatbed_refuses_loaded_adf) {
  fake_t *f = fake_new();
  f->lease_adf = 1;
  f->lease_h = 0;
  brj_scan_request_t rq = grey_rq(BRJ_SCAN_SRC_FLATBED);
  brj_scan_opts_t o;
  brj_scan_opts_default(&o);
  pages_t pg = {.ok = true};
  run_t r = run(f, &rq, &o, &pg);
  ASSERT_EQ_INT(r.r, BRJ_SCAN_ERR_FEEDER_LOADED);
  ASSERT_TRUE(!saw_x(f));
  ASSERT_TRUE(strstr(r.err, "feeder") != NULL);
  free(f);
}

TEST(scan_flatbed_probe_reports_paper) {
  // The lease says empty but the D probe says paper: refuse, as rule 4.
  fake_t *f = fake_new();
  f->d_reply = 0x80;
  brj_scan_request_t rq = grey_rq(BRJ_SCAN_SRC_FLATBED);
  brj_scan_opts_t o;
  brj_scan_opts_default(&o);
  pages_t pg = {.ok = true};
  run_t r = run(f, &rq, &o, &pg);
  ASSERT_EQ_INT(r.r, BRJ_SCAN_ERR_FEEDER_LOADED);
  ASSERT_TRUE(!saw_x(f));
  free(f);
}

TEST(scan_adf_empty_fails) {
  fake_t *f = fake_new();
  brj_scan_request_t rq = grey_rq(BRJ_SCAN_SRC_ADF);
  brj_scan_opts_t o;
  brj_scan_opts_default(&o);
  pages_t pg = {.ok = true};
  run_t r = run(f, &rq, &o, &pg);
  ASSERT_EQ_INT(r.r, BRJ_SCAN_ERR_FEEDER_EMPTY);
  ASSERT_TRUE(!saw_x(f));
  free(f);
}

TEST(scan_auto_follows_lease) {
  fake_t *f = fake_new();
  f->lease_adf = 1;
  f->lease_h = 0;
  put_row(f, 1, 16, 0);
  put_page_end(f, 1);
  put_session_end(f);
  brj_scan_request_t rq = grey_rq(BRJ_SCAN_SRC_AUTO);
  brj_scan_opts_t o;
  brj_scan_opts_default(&o);
  pages_t pg = {.ok = true};
  run_t r = run(f, &rq, &o, &pg);
  ASSERT_EQ_INT(r.r, BRJ_SCAN_OK);
  ASSERT_EQ_INT(pg.pages, 1);
  ASSERT_TRUE(pg.adf[0]);
  ASSERT_EQ_INT(f->nreq, 3);
  free(f);

  f = fake_new(); // adf = 2, flatbed
  put_row(f, 1, 16, 0);
  put_page_end(f, 1);
  put_session_end(f);
  pages_t pg2 = {.ok = true};
  r = run(f, &rq, &o, &pg2);
  ASSERT_EQ_INT(r.r, BRJ_SCAN_OK);
  ASSERT_EQ_INT(pg2.pages, 1);
  ASSERT_TRUE(!pg2.adf[0]);
  ASSERT_EQ_INT(pg2.height[0], 3484);
  ASSERT_EQ_INT(f->nreq, 4);
  ASSERT_EQ_INT(f->req[2][1], 'D');
  uint8_t b[256];
  brj_scan_px_area_t a = {0, 0, 2480, 3484};
  size_t n = brj_scan_req_start(b, sizeof b, 300, BRJ_SCAN_GRAY, 50, 50, &a);
  ASSERT_TRUE(req_is(f, 3, b, n));
  free(f);
}

// The feeder shifts a sub-area by an unknown rule (scan.md §5, fb-adf-loaded):
// refuse it rather than scan the wrong region. AUTO with paper loaded too.
TEST(scan_adf_subarea_rejected) {
  brj_scan_source_t srcs[] = {BRJ_SCAN_SRC_ADF, BRJ_SCAN_SRC_AUTO};
  for (size_t i = 0; i < 2; i++) {
    fake_t *f = fake_new();
    f->lease_adf = 1;
    f->lease_h = 0;
    put_row(f, 1, 16, 0);
    put_page_end(f, 1);
    put_session_end(f);
    brj_scan_request_t rq = grey_rq(srcs[i]);
    rq.area = SMALL;
    brj_scan_opts_t o;
    brj_scan_opts_default(&o);
    pages_t pg = {.ok = true};
    run_t r = run(f, &rq, &o, &pg);
    ASSERT_EQ_INT(r.r, BRJ_SCAN_ERR_INVALID);
    ASSERT_TRUE(strstr(r.err, "glass") != NULL);
    ASSERT_TRUE(!saw_x(f));
    ASSERT_EQ_INT(pg.pages, 0);
    free(f);
  }
}

// A session that ends before any page is a device failure, not success.
TEST(scan_no_pages_fails) {
  fake_t *f = fake_new();
  put_session_end(f);
  brj_scan_request_t rq = grey_rq(BRJ_SCAN_SRC_FLATBED);
  brj_scan_opts_t o;
  brj_scan_opts_default(&o);
  pages_t pg = {.ok = true};
  run_t r = run(f, &rq, &o, &pg);
  ASSERT_EQ_INT(r.r, BRJ_SCAN_ERR_DEVICE);
  ASSERT_TRUE(strstr(r.err, "no pages") != NULL);
  free(f);
}

// A page end with no image chunks used to be delivered as a padded blank
// image. It has no usable row, so it is a protocol error and reaches no sink.
TEST(scan_empty_flatbed_page_fails) {
  fake_t *f = fake_new();
  put_page_end(f, 1);
  put_session_end(f);
  brj_scan_request_t rq = grey_rq(BRJ_SCAN_SRC_FLATBED);
  rq.area = SMALL;
  brj_scan_opts_t o;
  brj_scan_opts_default(&o);
  pages_t pg = {.ok = true};
  run_t r = run(f, &rq, &o, &pg);
  ASSERT_EQ_INT(r.r, BRJ_SCAN_ERR_PROTOCOL);
  ASSERT_EQ_INT(pg.pages, 0);
  ASSERT_TRUE(strstr(r.err, "page 1") != NULL);
  free(f);
}

// A complete first page is kept; the empty second page rejects the batch.
TEST(scan_batch_empty_second_page_keeps_first) {
  fake_t *f = fake_new();
  f->lease_adf = 1;
  f->lease_h = 0;
  put_row(f, 1, 16, 0);
  put_page_end(f, 1);
  put_page_end(f, 2);
  put_session_end(f);
  brj_scan_request_t rq = grey_rq(BRJ_SCAN_SRC_ADF);
  brj_scan_opts_t o;
  brj_scan_opts_default(&o);
  pages_t pg = {.ok = true};
  run_t r = run(f, &rq, &o, &pg);
  ASSERT_EQ_INT(r.r, BRJ_SCAN_ERR_PROTOCOL);
  ASSERT_EQ_INT(pg.pages, 1);
  ASSERT_EQ_INT(pg.number[0], 1);
  ASSERT_TRUE(strstr(r.err, "page 2") != NULL);
  free(f);
}

TEST(scan_zero_length_raw_row_fails) {
  fake_t *f = fake_new();
  put_row(f, 1, 0, 0);
  put_page_end(f, 1);
  put_session_end(f);
  brj_scan_request_t rq = grey_rq(BRJ_SCAN_SRC_FLATBED);
  rq.area = SMALL;
  brj_scan_opts_t o;
  brj_scan_opts_default(&o);
  pages_t pg = {.ok = true};
  run_t r = run(f, &rq, &o, &pg);
  ASSERT_EQ_INT(r.r, BRJ_SCAN_ERR_PROTOCOL);
  ASSERT_EQ_INT(pg.pages, 0);
  ASSERT_TRUE(strstr(r.err, "page 1") != NULL);
  free(f);
}

TEST(scan_packbits_noop_row_fails) {
  fake_t *f = fake_new();
  static const uint8_t noops[] = {0x80, 0x80, 0x80, 0x80};
  put_data(f, 0x42, 1, noops, sizeof noops);
  put_page_end(f, 1);
  put_session_end(f);
  brj_scan_request_t rq = grey_rq(BRJ_SCAN_SRC_FLATBED);
  rq.area = SMALL;
  brj_scan_opts_t o;
  brj_scan_opts_default(&o);
  pages_t pg = {.ok = true};
  run_t r = run(f, &rq, &o, &pg);
  ASSERT_EQ_INT(r.r, BRJ_SCAN_ERR_PROTOCOL);
  ASSERT_EQ_INT(pg.pages, 0);
  ASSERT_TRUE(strstr(r.err, "page 1") != NULL);
  free(f);
}

// A rejected page while more data may follow aborts the session with ESC R;
// the original protocol error survives and a later scan still works.
TEST(scan_rejected_page_aborts_and_recovers) {
  fake_t *f = fake_new();
  put_page_end(f, 1); // no session end: the device is still streaming
  brj_scan_request_t rq = grey_rq(BRJ_SCAN_SRC_FLATBED);
  rq.area = SMALL;
  brj_scan_opts_t o;
  brj_scan_opts_default(&o);
  pages_t pg = {.ok = true};
  run_t r = run(f, &rq, &o, &pg);
  ASSERT_EQ_INT(r.r, BRJ_SCAN_ERR_PROTOCOL);
  ASSERT_EQ_INT(pg.pages, 0);
  ASSERT_TRUE(strstr(r.err, "page 1") != NULL);
  ASSERT_EQ_INT(f->after_x_len, 2);
  ASSERT_TRUE(memcmp(f->after_x, "\x1bR", 2) == 0);
  free(f);

  fake_t *g = fake_new();
  put_row(g, 1, 16, 0);
  put_page_end(g, 1);
  put_session_end(g);
  brj_scan_opts_t o2;
  brj_scan_opts_default(&o2);
  pages_t pg2 = {.ok = true};
  run_t r2 = run(g, &rq, &o2, &pg2);
  ASSERT_EQ_INT(r2.r, BRJ_SCAN_OK);
  ASSERT_EQ_INT(pg2.pages, 1);
  free(g);
}

// A flatbed lease with no height would make an empty A: refuse before X.
TEST(scan_flatbed_lease_no_height) {
  fake_t *f = fake_new();
  f->lease_h = 0; // adf = 2: glass
  brj_scan_request_t rq = grey_rq(BRJ_SCAN_SRC_FLATBED);
  brj_scan_opts_t o;
  brj_scan_opts_default(&o);
  pages_t pg = {.ok = true};
  run_t r = run(f, &rq, &o, &pg);
  ASSERT_EQ_INT(r.r, BRJ_SCAN_ERR_DEVICE);
  ASSERT_TRUE(strstr(r.err, "height") != NULL);
  ASSERT_TRUE(!saw_x(f));
  free(f);
}

TEST(scan_busy_greeting) {
  fake_t *f = fake_new();
  f->greeting[0] = "-NG 401\r\n";
  brj_scan_request_t rq = grey_rq(BRJ_SCAN_SRC_FLATBED);
  brj_scan_opts_t o;
  brj_scan_opts_default(&o);
  pages_t pg = {.ok = true};
  run_t r = run(f, &rq, &o, &pg);
  ASSERT_EQ_INT(r.r, BRJ_SCAN_ERR_BUSY);
  ASSERT_TRUE(r.secs < 1.0);
  free(f);
}

TEST(scan_bad_greeting) {
  fake_t *f = fake_new();
  f->greeting[0] = "HELLO\r\n";
  brj_scan_request_t rq = grey_rq(BRJ_SCAN_SRC_FLATBED);
  brj_scan_opts_t o;
  brj_scan_opts_default(&o);
  pages_t pg = {.ok = true};
  run_t r = run(f, &rq, &o, &pg);
  ASSERT_EQ_INT(r.r, BRJ_SCAN_ERR_PROTOCOL);
  ASSERT_TRUE(strstr(r.err, "HELLO") != NULL);
  free(f);
}

TEST(scan_greeting_timeout) {
  fake_t *f = fake_new();
  f->greeting[0] = "";
  brj_scan_request_t rq = grey_rq(BRJ_SCAN_SRC_FLATBED);
  brj_scan_opts_t o;
  brj_scan_opts_default(&o);
  o.reply_timeout_ms = 300;
  pages_t pg = {.ok = true};
  run_t r = run(f, &rq, &o, &pg);
  ASSERT_EQ_INT(r.r, BRJ_SCAN_ERR_TIMEOUT);
  ASSERT_TRUE(r.secs < 1.5);
  free(f);
}

TEST(scan_drop_mid_page_keeps_earlier) {
  fake_t *f = fake_new();
  f->lease_adf = 1;
  f->lease_h = 0;
  for (int i = 0; i < 2; i++)
    put_row(f, 1, 16, 0);
  put_page_end(f, 1);
  put_row(f, 2, 16, 0);
  f->close_after = f->stream_len;
  put_row(f, 2, 16, 0);
  put_page_end(f, 2);
  put_session_end(f);
  brj_scan_request_t rq = grey_rq(BRJ_SCAN_SRC_ADF);
  brj_scan_opts_t o;
  brj_scan_opts_default(&o);
  pages_t pg = {.ok = true};
  run_t r = run(f, &rq, &o, &pg);
  ASSERT_EQ_INT(r.r, BRJ_SCAN_ERR_IO);
  ASSERT_EQ_INT(pg.pages, 1);
  ASSERT_EQ_INT(pg.number[0], 1);
  free(f);
}

TEST(scan_stall_times_out) {
  fake_t *f = fake_new();
  for (int i = 0; i < 2; i++)
    put_row(f, 1, 2, 0);
  f->silent_after = f->stream_len;
  put_row(f, 1, 2, 0);
  put_page_end(f, 1);
  put_session_end(f);
  brj_scan_request_t rq = grey_rq(BRJ_SCAN_SRC_FLATBED);
  rq.area = SMALL;
  brj_scan_opts_t o;
  brj_scan_opts_default(&o);
  o.data_timeout_ms = 300;
  pages_t pg = {.ok = true};
  run_t r = run(f, &rq, &o, &pg);
  ASSERT_EQ_INT(r.r, BRJ_SCAN_ERR_TIMEOUT);
  ASSERT_EQ_INT(pg.pages, 0);
  ASSERT_TRUE(r.secs < 2.0);
  free(f);
}

static bool streamed(void *ctx) { return atomic_load(&((fake_t *)ctx)->streamed); }

TEST(scan_cancel_mid_page) {
  fake_t *f = fake_new();
  put_row(f, 1, 2, 0);
  f->silent_after = f->stream_len;
  put_row(f, 1, 2, 0);
  put_page_end(f, 1);
  put_session_end(f);
  brj_scan_request_t rq = grey_rq(BRJ_SCAN_SRC_FLATBED);
  rq.area = SMALL;
  brj_scan_opts_t o;
  brj_scan_opts_default(&o);
  o.canceled = streamed;
  o.cancel_ctx = f;
  pages_t pg = {.ok = true};
  run_t r = run(f, &rq, &o, &pg);
  ASSERT_EQ_INT(r.r, BRJ_SCAN_ERR_CANCELED);
  ASSERT_EQ_INT(pg.pages, 0);
  ASSERT_TRUE(r.secs < 1.0);
  // scan.md §6: ESC R, exactly 1b 52.
  ASSERT_EQ_INT(f->after_x_len, 2);
  ASSERT_TRUE(memcmp(f->after_x, "\x1bR", 2) == 0);
  free(f);
}

TEST(scan_device_status_byte) {
  fake_t *f = fake_new();
  f->lease_adf = 1;
  f->lease_h = 0;
  put_row(f, 1, 16, 0);
  put_page_end(f, 1);
  put(f, "\xc3", 1);
  brj_scan_request_t rq = grey_rq(BRJ_SCAN_SRC_ADF);
  brj_scan_opts_t o;
  brj_scan_opts_default(&o);
  pages_t pg = {.ok = true};
  run_t r = run(f, &rq, &o, &pg);
  ASSERT_EQ_INT(r.r, BRJ_SCAN_ERR_DEVICE);
  ASSERT_TRUE(strstr(r.err, "0xc3") != NULL);
  ASSERT_EQ_INT(pg.pages, 1);
  free(f);
}

TEST(scan_invalid_dpi) {
  fake_t *f = fake_new();
  brj_scan_request_t rq = grey_rq(BRJ_SCAN_SRC_FLATBED);
  rq.dpi = 250;
  brj_scan_opts_t o;
  brj_scan_opts_default(&o);
  pages_t pg = {.ok = true};
  run_t r = run(f, &rq, &o, &pg);
  ASSERT_EQ_INT(r.r, BRJ_SCAN_ERR_INVALID);
  ASSERT_EQ_INT(atomic_load(&f->nconn), 0);
  rq.dpi = 300;
  rq.brightness = 101;
  r = run(f, &rq, &o, &pg);
  ASSERT_EQ_INT(r.r, BRJ_SCAN_ERR_INVALID);
  ASSERT_EQ_INT(atomic_load(&f->nconn), 0);
  free(f);
}

TEST(scan_sink_abort) {
  fake_t *f = fake_new();
  f->lease_adf = 1;
  f->lease_h = 0;
  for (unsigned p = 1; p <= 2; p++) {
    put_row(f, p, 16, 0);
    put_page_end(f, p);
  }
  put_session_end(f);
  brj_scan_request_t rq = grey_rq(BRJ_SCAN_SRC_ADF);
  brj_scan_opts_t o;
  brj_scan_opts_default(&o);
  pages_t pg = {.ok = false};
  run_t r = run(f, &rq, &o, &pg);
  ASSERT_EQ_INT(r.r, BRJ_SCAN_ERR_SINK);
  ASSERT_EQ_INT(pg.pages, 1);
  free(f);
}

TEST(scan_result_strings) {
  for (int i = BRJ_SCAN_OK; i <= BRJ_SCAN_ERR_SINK; i++)
    ASSERT_TRUE(brj_scan_result_str((brj_scan_result_t)i)[0] != '\0');
}

int __wrap_getaddrinfo(const char *node, const char *service,
                       const struct addrinfo *hints, struct addrinfo **result) {
  return held_getaddrinfo(node, service, hints, result, true);
}

typedef struct {
  const char *host;
  brj_scan_opts_t opts;
  atomic_bool cancel, done;
  brj_scan_result_t result;
  int pages;
  double elapsed;
  bool probe;
} scan_attempt_t;

static bool cancel_attempt(void *ctx) {
  return atomic_load(&((scan_attempt_t *)ctx)->cancel);
}

static void *scan_attempt_main(void *arg) {
  scan_attempt_t *a = arg;
  char error[256];
  double start = now_s();
  if (a->probe) {
    bool loaded;
    a->result = brj_scan_probe(brj_model_j470dw(), a->host, &a->opts, &loaded,
                              error, sizeof error);
  } else {
    brj_scan_request_t rq = grey_rq(BRJ_SCAN_SRC_FLATBED);
    rq.area = SMALL;
    pages_t pages = {.ok = true};
    a->result = brj_scan_run(brj_model_j470dw(), a->host, &a->opts, &rq,
                            on_page, &pages, error, sizeof error);
    a->pages = pages.pages;
  }
  a->elapsed = now_s() - start;
  atomic_store(&a->done, true);
  return NULL;
}

static pthread_t start_attempt(scan_attempt_t *a, int port, int timeout, bool cancelable) {
  brj_scan_opts_default(&a->opts);
  a->opts.port = port;
  a->opts.connect_timeout_ms = timeout;
  if (cancelable) {
    a->opts.canceled = cancel_attempt;
    a->opts.cancel_ctx = a;
  }
  pthread_t thread;
  if (pthread_create(&thread, NULL, scan_attempt_main, a) != 0)
    abort();
  return thread;
}

static void scan_held_resolver(bool cancel, bool probe) {
  fake_t *f = fake_new();
  pthread_t server = fake_start(f);
  hold_resolver();
  scan_attempt_t a = {.host = HELD_HOST, .probe = probe};
  pthread_t thread = start_attempt(&a, f->port, cancel ? 5000 : 250, cancel);
  bool entered = wait_for_resolvers(1);
  atomic_store(&a.cancel, cancel);
  bool returned_while_held = wait_for_flag(&a.done, 800);
  release_resolver();
  pthread_join(thread, NULL);
  fake_stop(f, server);
  int connections = atomic_load(&f->nconn);
  free(f);

  ASSERT_TRUE(entered);
  ASSERT_TRUE(returned_while_held);
  ASSERT_EQ_INT(a.result, cancel ? BRJ_SCAN_ERR_CANCELED : BRJ_SCAN_ERR_TIMEOUT);
  if (!cancel)
    ASSERT_TRUE(a.elapsed >= 0.20 && a.elapsed < 0.8);
  ASSERT_EQ_INT(a.pages, 0);
  ASSERT_EQ_INT(connections, 0);
}

TEST(scan_cancel_during_resolution) { scan_held_resolver(true, false); }
TEST(scan_timeout_during_resolution) { scan_held_resolver(false, false); }
TEST(scan_probe_timeout_during_resolution) { scan_held_resolver(false, true); }

// Track the connecting socket in its owning thread while the listen queue is full.
static atomic_int blocked_port;
static atomic_bool dial_started, dial_closed, wait_for_late_ready, dial_ready;
static _Thread_local int blocked_fd = -1;

int __real_connect(int, const struct sockaddr *, socklen_t);
int __real_close(int);
int __real_poll(struct pollfd *, nfds_t, int);

int __wrap_connect(int fd, const struct sockaddr *addr, socklen_t len) {
  int rc = __real_connect(fd, addr, len);
  if (rc < 0 && errno == EINPROGRESS && addr->sa_family == AF_INET &&
      ntohs(((const struct sockaddr_in *)addr)->sin_port) == atomic_load(&blocked_port)) {
    blocked_fd = fd;
  }
  return rc;
}

int __wrap_poll(struct pollfd *fds, nfds_t count, int timeout) {
  if (count != 1 || fds[0].fd != blocked_fd)
    return __real_poll(fds, count, timeout);
  atomic_store(&dial_started, true);
  // Let the test drive a late ready event, including the loopback SYN retry.
  // Normal tests use the actual timeout passed by production.
  if (!atomic_load(&wait_for_late_ready))
    return __real_poll(fds, count, timeout);
  int rc = __real_poll(fds, count, 2700);
  atomic_store(&dial_ready, rc > 0);
  return rc;
}

int __wrap_close(int fd) {
  int rc = __real_close(fd);
  if (fd == blocked_fd) {
    blocked_fd = -1;
    atomic_store(&dial_closed, true);
  }
  return rc;
}

static void blocked_dial_case(bool late_ready) {
  int filler, port;
  int listener = blocked_connect_listener(&filler, &port);
  ASSERT_TRUE(listener >= 0);
  atomic_store(&blocked_port, port);
  atomic_store(&dial_started, false);
  atomic_store(&dial_closed, false);
  atomic_store(&dial_ready, false);
  atomic_store(&wait_for_late_ready, late_ready);
  scan_attempt_t a = {.host = "127.0.0.1"};
  pthread_t thread = start_attempt(&a, port, 4000, true);
  bool entered = wait_for_flag(&dial_started, 800);
  atomic_store(&a.cancel, true);
  bool returned = wait_for_flag(&a.done, 800);
  // Verify a stalled worker closes even when the listen queue stays full.
  bool closed = !late_ready && wait_for_flag(&dial_closed, 650);
  close(accept(listener, NULL, NULL));
  close(filler);
  bool peer_closed = false;
  if (late_ready) {
    closed = wait_for_flag(&dial_closed, 2900);
    struct pollfd p = {listener, POLLIN, 0};
    if (poll(&p, 1, 0) > 0) {
      int peer = accept(listener, NULL, NULL);
      char byte;
      if (peer >= 0) {
        peer_closed = recv(peer, &byte, 1, MSG_DONTWAIT) == 0;
        close(peer);
      }
    }
  }
  pthread_join(thread, NULL);
  atomic_store(&blocked_port, 0);

  fake_t *f = fake_new();
  f->lfd = listener;
  put_row(f, 1, 2, 0);
  put_page_end(f, 1);
  put_session_end(f);
  pthread_t server;
  if (pthread_create(&server, NULL, fake_main, f) != 0)
    abort();
  scan_attempt_t next = {.host = "127.0.0.1"};
  pthread_join(start_attempt(&next, port, 1000, false), NULL);
  fake_stop(f, server);
  int requests = f->nreq;
  free(f);

  ASSERT_TRUE(entered);
  ASSERT_TRUE(returned);
  ASSERT_TRUE(closed);
  if (late_ready) {
    ASSERT_TRUE(atomic_load(&dial_ready));
    ASSERT_TRUE(peer_closed); // EOF without any scanner request bytes
  }
  ASSERT_EQ_INT(a.result, BRJ_SCAN_ERR_CANCELED);
  ASSERT_EQ_INT(a.pages, 0);
  ASSERT_EQ_INT(next.result, BRJ_SCAN_OK);
  ASSERT_EQ_INT(next.pages, 1);
  ASSERT_EQ_INT(requests, 4); // query, lease, feeder check, start
}

TEST(scan_cancel_blocked_dial_then_scan_again) { blocked_dial_case(false); }
TEST(scan_late_dial_readiness_cannot_deliver_a_request) { blocked_dial_case(true); }

// --- the Windows profiles (scan.md §9) ---

static run_t run_as(brj_scan_profile_t p, fake_t *f, const brj_scan_request_t *rq,
                    brj_scan_opts_t *o, pages_t *pg) {
  pthread_t th = fake_start(f);
  o->port = f->port;
  run_t res = {0};
  res.r = brj_scan_run(brj_model_j470dw_scan(p), "127.0.0.1", o, rq, on_page, pg, res.err,
                       sizeof res.err);
  fake_stop(f, th);
  return res;
}

static bool req_text(const fake_t *f, int i, const char *want) {
  return req_is(f, i, (const uint8_t *)want, strlen(want));
}

TEST(scan_wia_dialogue) {
  fake_t *f = fake_new();
  put_row(f, 1, 16, 0);
  put_page_end(f, 1);
  put_session_end(f);
  brj_scan_request_t rq = grey_rq(BRJ_SCAN_SRC_FLATBED);
  rq.area = (brj_scan_area_t){847, 847, 847, 254}; // 100,100 100x30 px at 300 dpi
  brj_scan_opts_t o;
  brj_scan_opts_default(&o);
  pages_t pg = {.ok = true};
  ASSERT_EQ_INT(run_as(BRJ_SCAN_PROFILE_WIA, f, &rq, &o, &pg).r, BRJ_SCAN_OK);
  ASSERT_EQ_INT(atomic_load(&f->nconn), 1);
  ASSERT_EQ_INT(f->nreq, 3);
  ASSERT_TRUE(req_text(f, 0, "\x1bS\nFB\n\x80"));
  ASSERT_TRUE(req_text(f, 1, "\x1bI\nR=300,300\nM=GRAY64\n\n\x80"));
  ASSERT_TRUE(req_text(f, 2, "\x1bX\nR=300,300\nM=GRAY64\nC=RLENGTH\nB=50\nN=50\nU=OFF\n"
                             "A=88,88,200,118\nP=1\n\x80"));
  ASSERT_EQ_INT(pg.width[0], 100);
  ASSERT_EQ_INT(pg.height[0], 30);
  free(f);
}

TEST(scan_wia_auto_asks_for_the_feeder_first) {
  for (int adf = 1; adf <= 2; adf++) {
    fake_t *f = fake_new();
    f->lease_adf = adf;
    put_row(f, 1, 16, 0);
    put_page_end(f, 1);
    put_session_end(f);
    brj_scan_request_t rq = grey_rq(BRJ_SCAN_SRC_AUTO);
    brj_scan_opts_t o;
    brj_scan_opts_default(&o);
    pages_t pg = {.ok = true};
    ASSERT_EQ_INT(run_as(BRJ_SCAN_PROFILE_WIA, f, &rq, &o, &pg).r, BRJ_SCAN_OK);
    ASSERT_EQ_INT(atomic_load(&f->nconn), 2);
    ASSERT_EQ_INT(pg.adf[0], adf == 1);
    ASSERT_TRUE(req_text(f, 1, adf == 1 ? "\x1bS\nADF\n\x80" : "\x1bS\nFB\n\x80"));
    ASSERT_EQ_INT(pg.height[0], adf == 1 ? 4200 : 3507);
    free(f);
  }
}

// Windows goes on whatever status byte answers the source request.
TEST(scan_wia_source_reply_is_not_judged) {
  fake_t *f = fake_new();
  f->s_reply = 0xc2;
  put_row(f, 1, 16, 0);
  put_page_end(f, 1);
  put_session_end(f);
  brj_scan_request_t rq = grey_rq(BRJ_SCAN_SRC_FLATBED);
  brj_scan_opts_t o;
  brj_scan_opts_default(&o);
  pages_t pg = {.ok = true};
  ASSERT_EQ_INT(run_as(BRJ_SCAN_PROFILE_WIA, f, &rq, &o, &pg).r, BRJ_SCAN_OK);
  free(f);
}

TEST(scan_twain_wrong_source_is_refused) {
  for (int adf = 1; adf <= 2; adf++) {
    fake_t *f = fake_new();
    f->lease_adf = adf;
    brj_scan_request_t rq = grey_rq(adf == 1 ? BRJ_SCAN_SRC_FLATBED : BRJ_SCAN_SRC_ADF);
    brj_scan_opts_t o;
    brj_scan_opts_default(&o);
    pages_t pg = {.ok = true};
    ASSERT_EQ_INT(run_as(BRJ_SCAN_PROFILE_TWAIN, f, &rq, &o, &pg).r,
                  adf == 1 ? BRJ_SCAN_ERR_FEEDER_LOADED : BRJ_SCAN_ERR_FEEDER_EMPTY);
    ASSERT_TRUE(!saw_x(f));
    free(f);
  }
}

// Seen on the device (scan.md §9): S FB scans the glass past a loaded feeder.
TEST(scan_wia_glass_with_a_loaded_feeder) {
  fake_t *f = fake_new();
  f->lease_adf = 1;
  put_row(f, 1, 16, 0);
  put_page_end(f, 1);
  put_session_end(f);
  brj_scan_request_t rq = grey_rq(BRJ_SCAN_SRC_FLATBED);
  brj_scan_opts_t o;
  brj_scan_opts_default(&o);
  pages_t pg = {.ok = true};
  ASSERT_EQ_INT(run_as(BRJ_SCAN_PROFILE_WIA, f, &rq, &o, &pg).r, BRJ_SCAN_OK);
  ASSERT_TRUE(!pg.adf[0]);
  free(f);
}

// ... and after S ADF an empty feeder shows only in the reply to X.
TEST(scan_wia_empty_feeder) {
  fake_t *f = fake_new();
  brj_scan_request_t rq = grey_rq(BRJ_SCAN_SRC_ADF);
  brj_scan_opts_t o;
  brj_scan_opts_default(&o);
  pages_t pg = {.ok = true};
  run_t r = run_as(BRJ_SCAN_PROFILE_WIA, f, &rq, &o, &pg);
  ASSERT_EQ_INT(r.r, BRJ_SCAN_ERR_FEEDER_EMPTY);
  ASSERT_TRUE(strcmp(r.err, "the document feeder is empty") == 0);
  ASSERT_TRUE(saw_x(f));
  free(f);
}

TEST(scan_twain_dialogue) {
  fake_t *f = fake_new();
  f->lease_adf = 1;
  put_row(f, 1, 16, 0);
  put_page_end(f, 1);
  put_session_end(f);
  brj_scan_request_t rq = grey_rq(BRJ_SCAN_SRC_AUTO);
  rq.area = (brj_scan_area_t){0, 0, 20998, 29698};
  brj_scan_opts_t o;
  brj_scan_opts_default(&o);
  pages_t pg = {.ok = true};
  ASSERT_EQ_INT(run_as(BRJ_SCAN_PROFILE_TWAIN, f, &rq, &o, &pg).r, BRJ_SCAN_OK);
  ASSERT_EQ_INT(atomic_load(&f->nconn), 1);
  ASSERT_EQ_INT(f->nreq, 2);
  ASSERT_TRUE(req_text(f, 0, "\x1bI\nR=300,300\nM=GRAY64\nD=SIN\n\x80"));
  ASSERT_TRUE(req_text(f, 1, "\x1bX\nR=300,300\nM=GRAY64\nC=RLENGTH\nB=50\nN=50\n"
                             "A=35,0,2499,3484\nD=SIN\nG=0\n\x80"));
  ASSERT_EQ_INT(pg.width[0], 2456);
  ASSERT_EQ_INT(pg.height[0], 3484);
  free(f);
}

RUN_TESTS()
