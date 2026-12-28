// SPDX-License-Identifier: GPL-3.0-or-later
// HBP job API: spool, copies, duplex, raw-socket send (libbrj/hbp_job.c).
#define _GNU_SOURCE
#include "blocked_connect.h"
#include "held_resolver.h"
#include "brj.h"
#include "hbp_decode.h"
#include "hbp_job.h"
#include "test.h"

#include <arpa/inet.h>
#include <errno.h>
#include <dirent.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define A4 "iso_a4_210x297mm"
#define IN_W 2480u // A4 width at 300 dpi

// --- listener --------------------------------------------------------------

typedef struct {
  int lfd, port;
  size_t close_after; // 0: read to EOF; else reset the connection after this many bytes
  atomic_bool stall;  // accept, then never read (a device waiting for paper)
  atomic_bool stop;
  atomic_bool saw_data;
  atomic_int connections;
  unsigned char *d;
  size_t n, cap;
  pthread_t th;
} listener_t;

static void grow(listener_t *l, size_t need) {
  if (need <= l->cap)
    return;
  size_t nc = l->cap ? l->cap : 1 << 20;
  while (nc < need)
    nc *= 2;
  l->d = realloc(l->d, nc);
  if (!l->d)
    abort();
  l->cap = nc;
}

static void *listener_main(void *arg) {
  listener_t *l = arg;
  while (!atomic_load(&l->stop)) {
    struct pollfd p = {l->lfd, POLLIN, 0};
    if (poll(&p, 1, 20) <= 0)
      continue;
    int c = accept(l->lfd, NULL, NULL);
    if (c < 0)
      continue;
    atomic_fetch_add(&l->connections, 1);
    while (atomic_load(&l->stall) && !atomic_load(&l->stop))
      poll(NULL, 0, 20);
    for (;;) {
      grow(l, l->n + 65536);
      ssize_t r = read(c, l->d + l->n, 65536);
      if (r <= 0)
        break;
      l->n += (size_t)r;
      atomic_store(&l->saw_data, true);
      if (l->close_after && l->n >= l->close_after) {
        struct linger lg = {1, 0}; // RST, as a dropped connection would
        setsockopt(c, SOL_SOCKET, SO_LINGER, &lg, sizeof lg);
        break;
      }
    }
    close(c);
  }
  return NULL;
}

static void listener_start_on(listener_t *l, int port, size_t close_after) {
  memset(l, 0, sizeof *l);
  l->close_after = close_after;
  l->lfd = socket(AF_INET, SOCK_STREAM, 0);
  struct sockaddr_in a = {0};
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  a.sin_port = htons((uint16_t)port);
  socklen_t len = sizeof a;
  if (l->lfd < 0 || bind(l->lfd, (struct sockaddr *)&a, sizeof a) != 0 ||
      listen(l->lfd, 4) != 0 ||
      getsockname(l->lfd, (struct sockaddr *)&a, &len) != 0)
    abort();
  l->port = ntohs(a.sin_port);
  pthread_create(&l->th, NULL, listener_main, l);
}

static void listener_start(listener_t *l, size_t close_after) {
  listener_start_on(l, 0, close_after);
}

// Starts a listener on an already-chosen port after a delay, to model a
// printer that is temporarily off the network.
typedef struct {
  listener_t *l;
  int port, delay_ms;
} delayed_start_t;

static void *delayed_start_main(void *arg) {
  delayed_start_t *d = arg;
  struct timespec ts = {d->delay_ms / 1000, (d->delay_ms % 1000) * 1000000L};
  nanosleep(&ts, NULL);
  listener_start_on(d->l, d->port, 0);
  return NULL;
}

// Clears the stall flag after a delay, so a blocked send resumes.
typedef struct {
  listener_t *l;
  int delay_ms;
} unstall_t;

static void *unstall_main(void *arg) {
  unstall_t *u = arg;
  struct timespec ts = {u->delay_ms / 1000, (u->delay_ms % 1000) * 1000000L};
  nanosleep(&ts, NULL);
  atomic_store(&u->l->stall, false);
  return NULL;
}

static long long now_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void listener_stop(listener_t *l) {
  atomic_store(&l->stop, true);
  pthread_join(l->th, NULL);
  close(l->lfd);
}

static int closed_port(void) {
  listener_t l;
  listener_start(&l, 0);
  int port = l.port;
  listener_stop(&l);
  free(l.d);
  return port;
}

// --- spool dir -------------------------------------------------------------

static void make_tmpdir(char *buf, size_t len) {
  const char *t = getenv("TMPDIR");
  snprintf(buf, len, "%s/brj-hbpjob-XXXXXX", t && *t ? t : "/tmp");
  if (!mkdtemp(buf))
    abort();
}

static int count_entries(const char *dir) {
  DIR *d = opendir(dir);
  if (!d)
    return -1;
  int n = 0;
  struct dirent *e;
  while ((e = readdir(d)))
    if (strcmp(e->d_name, ".") && strcmp(e->d_name, ".."))
      n++;
  closedir(d);
  return n;
}

static void rm_dir(const char *dir) {
  DIR *d = opendir(dir);
  if (d) {
    struct dirent *e;
    while ((e = readdir(d))) {
      char p[1024];
      snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
      unlink(p);
    }
    closedir(d);
  }
  rmdir(dir);
}

// --- job helpers -----------------------------------------------------------

static brj_hbp_settings_t settings(const char *sides) {
  brj_hbp_request_t rq = {0};
  rq.media = A4;
  rq.media_type = "stationery";
  rq.sides = sides;
  rq.color = true;
  rq.quality = IPP_QUALITY_NORMAL;
  brj_hbp_settings_t s;
  char err[256];
  if (!brj_hbp_resolve(brj_model_j470dw(), &rq, &s, err, sizeof err)) {
    fprintf(stderr, "resolve failed: %s\n", err);
    abort();
  }
  return s;
}

static brj_hbp_cfg_t cfg_for(const char *spool, int port) {
  brj_hbp_cfg_t c = {0};
  c.host = "127.0.0.1";
  c.port = port;
  c.spool_dir = spool;
  c.max_attempts = 3;
  c.retry_delay_ms = 0;
  c.io_timeout_ms = 5000;
  return c;
}

static cups_page_header2_t header(unsigned lines) {
  cups_page_header2_t h;
  memset(&h, 0, sizeof h);
  h.HWResolution[0] = h.HWResolution[1] = 300;
  h.cupsWidth = IN_W;
  h.cupsHeight = lines;
  h.cupsBitsPerColor = 8;
  h.cupsBitsPerPixel = 24;
  h.cupsBytesPerLine = IN_W * 3;
  h.cupsColorSpace = CUPS_CSPACE_SRGB;
  h.cupsColorOrder = CUPS_ORDER_CHUNKED;
  return h;
}

typedef enum { INK_BLACK, INK_NOISE } ink_t;

// One sRGB page of `lines` lines, white except lines [from, to) where
// pixels [x0, x1) are inked. A4's first printable line is 75/600 in, so
// the tests' "8-line" pages ink lines 40-47 of 48.
static bool add_page(brj_hbp_job_t *j, unsigned page, unsigned lines,
                     unsigned from, unsigned to, unsigned x0, unsigned x1,
                     ink_t ink) {
  cups_page_header2_t h = header(lines);
  unsigned char *line = malloc(h.cupsBytesPerLine);
  bool ok = brj_hbp_start_page(j, &h, page);
  unsigned seed = page * 7919u;
  for (unsigned y = 0; y < lines && ok; y++) {
    memset(line, 0xFF, h.cupsBytesPerLine);
    if (y >= from && y < to)
      for (unsigned x = x0; x < x1; x++)
        for (int c = 0; c < 3; c++) {
          seed = seed * 1103515245u + 12345u;
          line[x * 3 + c] = ink == INK_BLACK ? 0 : (unsigned char)(seed >> 16);
        }
    ok = brj_hbp_write_line(j, y, line);
  }
  free(line);
  return ok && brj_hbp_end_page(j);
}

// Position of the first pass that carries ink, -1 if none.
static long first_ink(const hbpd_page_t *pg) {
  unsigned pos = 0;
  for (size_t q = 0; q < pg->num_passes; q++) {
    pos += pg->passes[q].feed_before;
    for (unsigned s = 0; s < pg->passes[q].slots; s++)
      if (pg->passes[q].rows[s])
        return pos;
  }
  return -1;
}

static bool parse(const listener_t *l, hbpd_job_t *out) {
  if (!hbpd_parse(l->d, l->n, out)) {
    fprintf(stderr, "  parse: %s\n", out->error);
    return false;
  }
  return true;
}

static bool canceled_after_first_bytes(void *ctx) {
  listener_t *listener = ctx;
  return atomic_load(&listener->saw_data);
}

// --- tests -----------------------------------------------------------------

TEST(hbp_job_one_page) {
  char spool[512];
  make_tmpdir(spool, sizeof spool);
  listener_t l;
  listener_start(&l, 0);
  brj_hbp_settings_t s = settings(NULL);
  brj_hbp_cfg_t c = cfg_for(spool, l.port);
  brj_hbp_job_t *j = brj_hbp_begin(&c, &s, 1, true);
  ASSERT_TRUE(j);
  ASSERT_TRUE(add_page(j, 1, 48, 40, 48, 0, IN_W, INK_BLACK));
  char err[256];
  bool ok = brj_hbp_finish(j, err, sizeof err);
  listener_stop(&l);
  if (!ok)
    fprintf(stderr, "  finish: %s\n", err);
  ASSERT_TRUE(ok);
  hbpd_job_t p;
  ASSERT_TRUE(parse(&l, &p));
  ASSERT_EQ_INT(p.num_pages, 1);
  ASSERT_TRUE(first_ink(&p.pages[0]) >= 0);
  ASSERT_EQ_INT(p.pages[0].feed_total, 291760);
  hbpd_free(&p);
  ASSERT_EQ_INT(count_entries(spool), 0);
  free(l.d);
  rm_dir(spool);
}

// Ink of its own per page, so that the output tells which page is which.
static bool numbered_page(brj_hbp_job_t *j, unsigned page) {
  return add_page(j, page, 400, 40 * page, 40 * page + 8, 0, IN_W, INK_BLACK);
}

// The pages of a job as digits, 'B' for a blank one, each followed by how it
// ends: 't' before the form feed, '.' form feed only, '!' neither.
static void sequence(const char *sides, unsigned pages, int copies, bool collate,
                     char *out) {
  char spool[512];
  make_tmpdir(spool, sizeof spool);
  listener_t l;
  listener_start(&l, 0);
  brj_hbp_settings_t s = settings(sides);
  brj_hbp_cfg_t c = cfg_for(spool, l.port);
  brj_hbp_job_t *j = brj_hbp_begin(&c, &s, copies, collate);
  bool ok = j;
  for (unsigned i = 1; ok && i <= pages; i++)
    ok = numbered_page(j, i);
  ok = ok && brj_hbp_finish(j, NULL, 0);
  listener_stop(&l);
  hbpd_job_t p;
  *out = 0;
  if (!ok || !parse(&l, &p))
    return;
  for (size_t i = 0; i < p.num_pages; i++) {
    const hbpd_page_t *pg = &p.pages[i];
    long at = first_ink(pg);
    // A turned page has its ink at the far end.
    unsigned line = at < 0 ? 0 : (unsigned)(at - 16720) / 80 + 34;
    if (at >= 0 && pg->h.S[2] == 64)
      line = 3505 - line;
    *out++ = at < 0 ? 'B' : (char)('0' + line / 40);
    *out++ = !pg->form_feed ? '!' : pg->more_pages ? 't' : '.';
  }
  *out = 0;
  hbpd_free(&p);
  free(l.d);
  rm_dir(spool);
}

// Page orders and page ends seen in the Windows driver's jobs (hbp.md §4.3).
TEST(hbp_job_copies) {
  static const struct {
    const char *sides;
    unsigned pages;
    int copies;
    bool collate;
    const char *want;
  } t[] = {
      {NULL, 1, 1, false, "1."},
      {NULL, 3, 1, false, "1t2t3."},
      {NULL, 1, 2, false, "1t1!"},
      {NULL, 2, 2, false, "1t1t2t2!"},
      {NULL, 2, 2, true, "1t2t1t2!"},
      {"two-sided-long-edge", 3, 2, false, "1.2.1.2.3.B.3.B."},
      {"two-sided-short-edge", 4, 2, false, "1.2.1.2.3.4.3.4."},
      {"two-sided-long-edge", 3, 2, true, "1.2.3.B.1.2.3.B."}};
  for (size_t i = 0; i < sizeof t / sizeof *t; i++) {
    char got[64];
    sequence(t[i].sides, t[i].pages, t[i].copies, t[i].collate, got);
    ASSERT_EQ_STR(got, t[i].want);
  }
}

// How the pages of a one-sided job end, as in sequence(), with ink from line
// `top` to the end of the page.
static void page_ends(brj_hbp_request_t rq, unsigned top, unsigned pages, int copies,
                      char *out) {
  char spool[512], err[256];
  make_tmpdir(spool, sizeof spool);
  listener_t l;
  listener_start(&l, 0);
  brj_hbp_settings_t s;
  bool ok = brj_hbp_resolve(brj_model_j470dw(), &rq, &s, err, sizeof err);
  brj_hbp_cfg_t c = cfg_for(spool, l.port);
  brj_hbp_job_t *j = ok ? brj_hbp_begin(&c, &s, copies, false) : NULL;
  ok = j;
  for (unsigned i = 1; ok && i <= pages; i++)
    ok = add_page(j, i, 3508, top, 3300, 0, IN_W, INK_BLACK);
  ok = ok && brj_hbp_finish(j, NULL, 0);
  listener_stop(&l);
  hbpd_job_t p;
  *out = 0;
  if (!ok || !parse(&l, &p))
    return;
  for (size_t i = 0; i < p.num_pages; i++)
    *out++ = !p.pages[i].form_feed ? '!' : p.pages[i].more_pages ? 't' : '.';
  *out = 0;
  hbpd_free(&p);
  free(l.d);
  rm_dir(spool);
}

// `t` is for bordered A4 and Letter in Draft and Normal only. The last copy
// lacks its form feed only where `t` would come after the page's last feed.
TEST(hbp_job_page_ends) {
  const char *a4 = "iso_a4_210x297mm", *plain = "stationery";
  const struct {
    brj_hbp_request_t rq;
    unsigned top;
    int copies;
    const char *want;
  } t[] = {
      {{.media = a4, .media_type = plain, .quality = IPP_QUALITY_NORMAL}, 3200, 1, "t."},
      {{.media = a4, .media_type = plain, .quality = IPP_QUALITY_NORMAL}, 3200, 2, "ttt."},
      {{.media = a4, .media_type = plain, .quality = IPP_QUALITY_DRAFT}, 3200, 2, "ttt."},
      {{.media = "na_letter_8.5x11in", .media_type = plain, .quality = IPP_QUALITY_NORMAL}, 2900, 2, "ttt."},
      {{.media = "iso_a5_148x210mm", .media_type = plain, .quality = IPP_QUALITY_NORMAL}, 40, 2, "...."},
      {{.media = a4, .media_type = plain, .quality = IPP_QUALITY_NORMAL, .photographic = true}, 40, 1, ".."},
      {{.media = a4, .media_type = plain, .quality = IPP_QUALITY_NORMAL, .borderless = true}, 40, 1, ".."},
      {{.media = a4, .media_type = "stationery-inkjet", .quality = IPP_QUALITY_NORMAL}, 40, 2, "...."}};
  for (size_t i = 0; i < sizeof t / sizeof *t; i++) {
    char got[64];
    page_ends(t[i].rq, t[i].top, 2, t[i].copies, got);
    ASSERT_EQ_STR(got, t[i].want);
  }
}

// The stream of a job with these pages, by number ('0' is blank).
static uint8_t *job_stream(const char *sides, const char *pages, int copies, bool collate,
                           bool reuse, size_t *len) {
  char spool[512];
  make_tmpdir(spool, sizeof spool);
  brj_hbp_settings_t s = settings(sides);
  brj_hbp_cfg_t c = cfg_for(spool, 1);
  c.reuse_pages = reuse;
  brj_hbp_job_t *j = brj_hbp_begin(&c, &s, copies, collate);
  bool ok = j;
  for (const char *p = pages; ok && *p; p++)
    ok = add_page(j, (unsigned)(*p - '0'), 3508, 3000, *p == '0' ? 3000 : 3300, 0, IN_W,
                  INK_NOISE);
  FILE *f = tmpfile();
  if (!ok || !f || !brj_hbp_finish_to_fd(j, fileno(f), NULL, 0))
    abort();
  *len = (size_t)lseek(fileno(f), 0, SEEK_END);
  uint8_t *d = malloc(*len);
  if (!d || pread(fileno(f), d, *len, 0) != (ssize_t)*len)
    abort();
  fclose(f);
  rm_dir(spool);
  return d;
}

// The stream of one borderless black A4 page of w x h pixels.
static uint8_t *black_page(unsigned w, unsigned h, unsigned dpi, bool printer_colors,
                           size_t *len) {
  char spool[512], err[256];
  make_tmpdir(spool, sizeof spool);
  const brj_hbp_request_t rq = {.media = A4, .media_type = "stationery", .color = true,
                                .quality = IPP_QUALITY_NORMAL, .borderless = true,
                                .printer_colors = printer_colors};
  brj_hbp_settings_t s;
  if (!brj_hbp_resolve(brj_model_j470dw(), &rq, &s, err, sizeof err))
    abort();
  brj_hbp_cfg_t c = cfg_for(spool, 1);
  brj_hbp_job_t *j = brj_hbp_begin(&c, &s, 1, true);
  cups_page_header2_t hdr = {.HWResolution = {dpi, dpi}, .cupsWidth = w, .cupsHeight = h,
                             .cupsBitsPerColor = 8, .cupsBitsPerPixel = 8,
                             .cupsBytesPerLine = w, .cupsColorSpace = CUPS_CSPACE_SW};
  uint8_t *line = calloc(1, w);
  bool ok = j && line && brj_hbp_start_page(j, &hdr, 1);
  for (unsigned y = 0; ok && y < h; y++)
    ok = brj_hbp_write_line(j, y, line);
  FILE *f = tmpfile();
  if (!ok || !f || !brj_hbp_end_page(j) || !brj_hbp_finish_to_fd(j, fileno(f), NULL, 0))
    abort();
  *len = (size_t)lseek(fileno(f), 0, SEEK_END);
  uint8_t *d = malloc(*len);
  if (!d || pread(fileno(f), d, *len, 0) != (ssize_t)*len)
    abort();
  fclose(f);
  free(line);
  rm_dir(spool);
  return d;
}

// Borderless, a page of the paper's size reaches past its edges like the
// larger one that Windows asks programs for.
TEST(hbp_job_enlarges_borderless) {
  for (int colors = 0; colors < 2; colors++) {
    size_t n, m;
    uint8_t *paper = black_page(2480, 3508, 300, colors, &n);
    uint8_t *windows = black_page(2586, 3614, 300, colors, &m);
    ASSERT_EQ_INT(n, m);
    ASSERT_TRUE(memcmp(paper, windows, n) == 0);
    free(paper);
    free(windows);
  }
}

// CUPS makes the copies itself: repeated pages must print like copies made
// here, and like Brother's driver, not with noise of their own.
TEST(hbp_job_reuses_repeated_pages) {
  static const struct {
    const char *sides, *pages, *doc;
    int copies;
    bool collate;
  } t[] = {{NULL, "1212", "12", 2, true},
           {NULL, "1122", "12", 2, false},
           {NULL, "111", "1", 3, false},
           {NULL, "123", "123", 1, false},
           {NULL, "1010", "10", 2, true}, // the last copy ends in a blank page
           {NULL, "1100", "10", 2, false},
           {"two-sided-long-edge", "12341234", "1234", 2, true},
           {"two-sided-long-edge", "1212", "12", 2, false},
           {"two-sided-long-edge", "11", "11", 1, false}}; // front and back
  for (size_t i = 0; i < sizeof t / sizeof *t; i++) {
    size_t n, m;
    uint8_t *got = job_stream(t[i].sides, t[i].pages, 1, true, true, &n);
    uint8_t *want = job_stream(t[i].sides, t[i].doc, t[i].copies, t[i].collate, false, &m);
    ASSERT_EQ_INT(n, m);
    ASSERT_TRUE(memcmp(got, want, n) == 0);
    free(got);
    free(want);
  }
}

// Blank pages repeat in ordinary documents too, which are no copies then.
TEST(hbp_job_does_not_reuse_blank_pages) {
  static const char *const pages[] = {"10203", "10200", "00"};
  for (size_t i = 0; i < sizeof pages / sizeof *pages; i++) {
    size_t n, m;
    uint8_t *got = job_stream(NULL, pages[i], 1, true, true, &n);
    uint8_t *want = job_stream(NULL, pages[i], 1, true, false, &m);
    ASSERT_TRUE(n == m && memcmp(got, want, n) == 0);
    free(got);
    free(want);
  }
}

static void duplex_job(const char *sides, hbpd_job_t *p, bool *ok) {
  char spool[512];
  make_tmpdir(spool, sizeof spool);
  listener_t l;
  listener_start(&l, 0);
  brj_hbp_settings_t s = settings(sides);
  brj_hbp_cfg_t c = cfg_for(spool, l.port);
  brj_hbp_job_t *j = brj_hbp_begin(&c, &s, 1, true);
  *ok = j && add_page(j, 1, 48, 40, 48, 0, IN_W, INK_BLACK) &&
        add_page(j, 2, 48, 40, 48, 0, IN_W, INK_BLACK) &&
        add_page(j, 3, 48, 40, 48, 0, IN_W, INK_BLACK) &&
        brj_hbp_finish(j, NULL, 0);
  listener_stop(&l);
  *ok = *ok && parse(&l, p);
  *ok = *ok && count_entries(spool) == 0;
  free(l.d);
  rm_dir(spool);
}

TEST(hbp_job_duplex_long) {
  hbpd_job_t p;
  bool ok;
  duplex_job("two-sided-long-edge", &p, &ok);
  ASSERT_TRUE(ok);
  ASSERT_EQ_INT(p.num_pages, 4);
  for (size_t i = 0; i < 4; i++) {
    const hbpd_header_t *h = &p.pages[i].h;
    ASSERT_TRUE(h->has_duplex);
    ASSERT_EQ_INT(h->dup_side, i % 2 ? 2 : 1);
    // A turned page's third margin leaves out its 4 pixels of padding.
    ASSERT_EQ_INT(h->S[2], i % 2 ? 64 : 68);
    ASSERT_EQ_INT(p.pages[i].num_bands, 20);
  }
  // Backs carry their top-of-page ink at the bottom; the added one is blank.
  ASSERT_TRUE(first_ink(&p.pages[0]) < first_ink(&p.pages[1]));
  ASSERT_EQ_INT(first_ink(&p.pages[3]), -1);
  ASSERT_EQ_INT(p.pages[3].feed_total, 291760);
  hbpd_free(&p);
}

TEST(hbp_job_duplex_short) {
  hbpd_job_t p;
  bool ok;
  duplex_job("two-sided-short-edge", &p, &ok);
  ASSERT_TRUE(ok);
  ASSERT_EQ_INT(p.num_pages, 4);
  const brj_hbp_settings_t own = settings(NULL);
  const brj_hbp_layout_t *lay = &own.layout;
  for (size_t i = 0; i < 4; i++) {
    const hbpd_header_t *h = &p.pages[i].h;
    ASSERT_TRUE(h->has_duplex);
    ASSERT_EQ_INT(h->dup_side, i % 2 ? 2 : 1);
    ASSERT_EQ_INT(h->S[0], lay->S[0]);
    ASSERT_EQ_INT(h->S[1], lay->S[1]);
  }
  ASSERT_EQ_INT(first_ink(&p.pages[0]), first_ink(&p.pages[1]));
  hbpd_free(&p);
}

// A turned back: ink in the top-left corner comes out at the bottom, on the
// right of its row.
TEST(hbp_job_rotate_content) {
  char spool[512];
  make_tmpdir(spool, sizeof spool);
  listener_t l;
  listener_start(&l, 0);
  brj_hbp_settings_t s = settings("two-sided-long-edge");
  brj_hbp_cfg_t c = cfg_for(spool, l.port);
  brj_hbp_job_t *j = brj_hbp_begin(&c, &s, 1, true);
  ASSERT_TRUE(j);
  ASSERT_TRUE(add_page(j, 1, 48, 40, 48, 200, 300, INK_BLACK));
  ASSERT_TRUE(add_page(j, 2, 48, 40, 48, 200, 300, INK_BLACK));
  ASSERT_TRUE(brj_hbp_finish(j, NULL, 0));
  listener_stop(&l);
  hbpd_job_t p;
  ASSERT_TRUE(parse(&l, &p));
  ASSERT_EQ_INT(p.num_pages, 2);
  const hbpd_page_t *pg = &p.pages[1];
  ASSERT_TRUE(first_ink(pg) > 291760 / 2);
  size_t rb = s.row_bytes, inked = 0;
  uint8_t *row = malloc(rb);
  for (size_t q = 0; q < pg->num_passes; q++)
    for (unsigned k = 0; k < pg->passes[q].slots; k++) {
      if (!pg->passes[q].rows[k])
        continue;
      memset(row, 0, rb);
      size_t n = hbpd_unpack_row(pg->passes[q].rows[k],
                                 pg->passes[q].row_len[k], row, rb);
      ASSERT_TRUE(n != SIZE_MAX);
      for (size_t b = 0; b < rb; b++)
        if (row[b]) {
          ASSERT_TRUE(b > rb / 2);
          inked++;
        }
    }
  free(row);
  ASSERT_TRUE(inked > 0);
  hbpd_free(&p);
  free(l.d);
  rm_dir(spool);
}

TEST(hbp_unreachable) {
  char spool[512];
  make_tmpdir(spool, sizeof spool);
  brj_hbp_settings_t s = settings(NULL);
  brj_hbp_cfg_t c = cfg_for(spool, closed_port());
  brj_hbp_job_t *j = brj_hbp_begin(&c, &s, 1, true);
  ASSERT_TRUE(j);
  ASSERT_TRUE(add_page(j, 1, 48, 40, 48, 0, IN_W, INK_BLACK));
  char err[256] = "";
  ASSERT_TRUE(!brj_hbp_finish(j, err, sizeof err));
  ASSERT_TRUE(strstr(err, "3 attempts") != NULL);
  ASSERT_EQ_INT(count_entries(spool), 0);
  rm_dir(spool);
}

// A noisy page big enough that the job is several MiB.
static brj_hbp_job_t *big_job(const brj_hbp_cfg_t *c,
                              const brj_hbp_settings_t *s) {
  brj_hbp_job_t *j = brj_hbp_begin(c, s, 2, true);
  if (j && !add_page(j, 1, 600, 0, 600, 0, IN_W, INK_NOISE)) {
    brj_hbp_abort(j);
    return NULL;
  }
  return j;
}

TEST(hbp_retry_after_temporary_outage) {
  char spool[512];
  make_tmpdir(spool, sizeof spool);
  int port = closed_port();
  brj_hbp_settings_t s = settings(NULL);
  brj_hbp_cfg_t c = cfg_for(spool, port);
  c.retry_delay_ms = 600, c.connect_timeout_ms = 100;
  brj_hbp_job_t *j = brj_hbp_begin(&c, &s, 1, true);
  ASSERT_TRUE(j);
  ASSERT_TRUE(add_page(j, 1, 48, 40, 48, 0, IN_W, INK_BLACK));

  listener_t l;
  delayed_start_t d = {&l, port, 200};
  pthread_t th;
  ASSERT_EQ_INT(pthread_create(&th, NULL, delayed_start_main, &d), 0);
  char err[256] = "";
  bool ok = brj_hbp_finish(j, err, sizeof err);
  pthread_join(th, NULL);
  listener_stop(&l);
  ASSERT_TRUE(ok);
  ASSERT_EQ_INT(atomic_load(&l.connections), 1);
  ASSERT_EQ_INT(count_entries(spool), 0);
  free(l.d);
  rm_dir(spool);
}

TEST(hbp_stalled_send_resumes) {
  char spool[512];
  make_tmpdir(spool, sizeof spool);
  listener_t l;
  listener_start(&l, 0);
  atomic_store(&l.stall, true);
  brj_hbp_settings_t s = settings(NULL);
  brj_hbp_cfg_t c = cfg_for(spool, l.port);
  brj_hbp_job_t *j = big_job(&c, &s);
  ASSERT_TRUE(j);

  unstall_t u = {&l, 300};
  pthread_t th;
  ASSERT_EQ_INT(pthread_create(&th, NULL, unstall_main, &u), 0);
  long long t0 = now_ms();
  char err[256] = "";
  bool ok = brj_hbp_finish(j, err, sizeof err);
  long long elapsed = now_ms() - t0;
  pthread_join(th, NULL);
  listener_stop(&l);
  ASSERT_TRUE(ok);
  ASSERT_TRUE(elapsed < 5000);
  ASSERT_EQ_INT(atomic_load(&l.connections), 1);
  ASSERT_EQ_INT(count_entries(spool), 0);
  free(l.d);
  rm_dir(spool);
}

TEST(hbp_open_socket_leaves_submission_unconfirmed) {
  char spool[512];
  make_tmpdir(spool, sizeof spool);
  listener_t l;
  listener_start(&l, 0);
  atomic_store(&l.stall, true);
  brj_hbp_cfg_t c = cfg_for(spool, l.port);
  c.close_timeout_ms = 250;
  brj_hbp_settings_t s = settings(NULL);
  brj_hbp_job_t *j = brj_hbp_begin(&c, &s, 1, true);
  ASSERT_TRUE(j);
  ASSERT_TRUE(add_page(j, 1, 48, 40, 48, 0, IN_W, INK_BLACK));
  char err[256] = "";
  bool ok = brj_hbp_finish(j, err, sizeof err);
  listener_stop(&l);
  free(l.d);
  int remaining = count_entries(spool);
  rm_dir(spool);

  ASSERT_TRUE(!ok);
  ASSERT_TRUE(strstr(err, "check the printout") != NULL);
  ASSERT_EQ_INT(atomic_load(&l.connections), 1);
  ASSERT_EQ_INT(remaining, 0);
}

// A device still printing its buffer keeps the connection open longer than
// any stall while sending; that is a finished job, not an uncertain one.
TEST(hbp_waits_for_a_device_that_closes_late) {
  char spool[512];
  make_tmpdir(spool, sizeof spool);
  listener_t l;
  listener_start(&l, 0);
  atomic_store(&l.stall, true);
  brj_hbp_cfg_t c = cfg_for(spool, l.port);
  c.io_timeout_ms = 100;
  c.close_timeout_ms = 10000;
  brj_hbp_settings_t s = settings(NULL);
  brj_hbp_job_t *j = brj_hbp_begin(&c, &s, 1, true);
  ASSERT_TRUE(j);
  ASSERT_TRUE(add_page(j, 1, 48, 40, 48, 0, IN_W, INK_BLACK));
  unstall_t u = {&l, 600};
  pthread_t th;
  ASSERT_EQ_INT(pthread_create(&th, NULL, unstall_main, &u), 0);
  char err[256] = "";
  bool ok = brj_hbp_finish(j, err, sizeof err);
  pthread_join(th, NULL);
  listener_stop(&l);
  free(l.d);
  rm_dir(spool);
  ASSERT_TRUE(ok);
  ASSERT_EQ_STR(err, "");
}

TEST(hbp_no_retry_after_partial_send) {
  char spool[512];
  make_tmpdir(spool, sizeof spool);
  listener_t l;
  listener_start(&l, 10000);
  brj_hbp_settings_t s = settings(NULL);
  brj_hbp_cfg_t c = cfg_for(spool, l.port);
  brj_hbp_job_t *j = big_job(&c, &s);
  ASSERT_TRUE(j);
  char err[256] = "";
  bool ok = brj_hbp_finish(j, err, sizeof err);
  listener_stop(&l);
  ASSERT_TRUE(!ok);
  ASSERT_TRUE(strstr(err, "not retried") != NULL);
  ASSERT_EQ_INT(atomic_load(&l.connections), 1);
  ASSERT_EQ_INT(count_entries(spool), 0);
  free(l.d);
  rm_dir(spool);
}

TEST(hbp_cancel_during_send) {
  char spool[512];
  make_tmpdir(spool, sizeof spool);
  brj_hbp_settings_t s = settings(NULL);

  // The full job, for its size.
  listener_t full;
  listener_start(&full, 0);
  brj_hbp_cfg_t c = cfg_for(spool, full.port);
  brj_hbp_job_t *j = big_job(&c, &s);
  ASSERT_TRUE(j);
  ASSERT_TRUE(brj_hbp_finish(j, NULL, 0));
  listener_stop(&full);

  listener_t l;
  listener_start(&l, 0);
  c = cfg_for(spool, l.port);
  c.canceled = canceled_after_first_bytes;
  c.cancel_ctx = &l;
  j = big_job(&c, &s);
  ASSERT_TRUE(j);
  char err[256] = "";
  ASSERT_TRUE(brj_hbp_finish(j, err, sizeof err));
  listener_stop(&l);
  ASSERT_TRUE(l.n > 0 && l.n < full.n);
  ASSERT_TRUE(strstr(err, "partial output") != NULL);
  ASSERT_EQ_INT(count_entries(spool), 0);
  free(full.d);
  free(l.d);
  rm_dir(spool);
}

static long long mono_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static bool canceled_after_deadline(void *ctx) {
  return mono_ms() >= *(const long long *)ctx;
}

TEST(hbp_cancel_during_connect) {
  int filler, port;
  int listener = blocked_connect_listener(&filler, &port);
  ASSERT_TRUE(listener >= 0);
  char spool[512];
  make_tmpdir(spool, sizeof spool);
  brj_hbp_cfg_t cfg = cfg_for(spool, port);
  cfg.connect_timeout_ms = 2500;
  long long cancel_at = 0;
  cfg.canceled = canceled_after_deadline;
  cfg.cancel_ctx = &cancel_at;
  brj_hbp_settings_t s = settings(NULL);
  brj_hbp_job_t *j = brj_hbp_begin(&cfg, &s, 1, true);
  ASSERT_TRUE(j);
  ASSERT_TRUE(add_page(j, 1, 48, 40, 48, 0, IN_W, INK_BLACK));
  char err[256] = "";
  long long start = mono_ms();
  cancel_at = start + 200;
  bool ok = brj_hbp_finish(j, err, sizeof err);
  long long elapsed = mono_ms() - start;
  int remaining = count_entries(spool);
  close(filler);
  close(listener);
  rm_dir(spool);
  ASSERT_TRUE(ok);
  ASSERT_TRUE(elapsed < 1200);
  ASSERT_EQ_STR(err, "");
  ASSERT_EQ_INT(remaining, 0);
}

int __wrap_getaddrinfo(const char *node, const char *service,
                       const struct addrinfo *hints, struct addrinfo **result) {
  return held_getaddrinfo(node, service, hints, result, true);
}

typedef struct {
  brj_hbp_job_t *job;
  atomic_bool done;
  bool ok;
  char error[256];
} print_attempt_t;

static void *finish_print(void *arg) {
  print_attempt_t *a = arg;
  a->ok = brj_hbp_finish(a->job, a->error, sizeof a->error);
  atomic_store(&a->done, true);
  return NULL;
}

TEST(hbp_connect_deadline_includes_resolution) {
  char spool[512];
  make_tmpdir(spool, sizeof spool);
  listener_t listener;
  listener_start(&listener, 0);
  brj_hbp_cfg_t cfg = cfg_for(spool, listener.port);
  cfg.host = HELD_HOST;
  cfg.connect_timeout_ms = 250;
  cfg.max_attempts = 1;
  brj_hbp_settings_t settings_normal = settings(NULL);
  print_attempt_t a = {.job = brj_hbp_begin(&cfg, &settings_normal, 1, true)};
  ASSERT_TRUE(a.job);
  ASSERT_TRUE(add_page(a.job, 1, 48, 40, 48, 0, IN_W, INK_BLACK));
  hold_resolver();
  pthread_t thread;
  if (pthread_create(&thread, NULL, finish_print, &a) != 0)
    abort();
  bool entered = wait_for_resolvers(1);
  bool returned = wait_for_flag(&a.done, 800);
  int remaining = count_entries(spool);
  release_resolver();
  pthread_join(thread, NULL);
  listener_stop(&listener);
  int connections = atomic_load(&listener.connections);
  free(listener.d);
  rm_dir(spool);

  ASSERT_TRUE(entered);
  ASSERT_TRUE(returned);
  ASSERT_TRUE(!a.ok);
  ASSERT_TRUE(strstr(a.error, strerror(ETIMEDOUT)));
  ASSERT_EQ_INT(remaining, 0);
  ASSERT_EQ_INT(connections, 0);
}

TEST(hbp_cancel_during_retry_wait) {
  char spool[512];
  make_tmpdir(spool, sizeof spool);
  brj_hbp_settings_t s = settings(NULL);
  brj_hbp_cfg_t c = cfg_for(spool, closed_port());
  c.retry_delay_ms = 2000, c.connect_timeout_ms = 100;
  long long cancel_at = now_ms() + 250;
  c.canceled = canceled_after_deadline;
  c.cancel_ctx = &cancel_at;
  brj_hbp_job_t *j = brj_hbp_begin(&c, &s, 1, true);
  ASSERT_TRUE(j);
  ASSERT_TRUE(add_page(j, 1, 48, 40, 48, 0, IN_W, INK_BLACK));
  long long t0 = now_ms();
  ASSERT_TRUE(brj_hbp_finish(j, NULL, 0)); // a cancel, not an error
  ASSERT_TRUE(now_ms() - t0 < 1200);
  ASSERT_EQ_INT(count_entries(spool), 0);
  rm_dir(spool);
}

// The device stops reading (no paper); the owner cancels. The cancel must
// be seen while the write is blocked, long before the stall limit.
TEST(hbp_cancel_while_stalled) {
  char spool[512];
  make_tmpdir(spool, sizeof spool);
  brj_hbp_settings_t s = settings(NULL);
  listener_t l;
  listener_start(&l, 0);
  atomic_store(&l.stall, true); // set before the job connects
  brj_hbp_cfg_t c = cfg_for(spool, l.port);
  c.io_timeout_ms = 60000;
  long long cancel_at = 0;
  c.canceled = canceled_after_deadline;
  c.cancel_ctx = &cancel_at;
  brj_hbp_job_t *j = big_job(&c, &s);
  ASSERT_TRUE(j);
  long long t0 = mono_ms();
  cancel_at = t0 + 500; // after the socket buffers have filled
  char err[256] = "";
  bool ok = brj_hbp_finish(j, err, sizeof err);
  long long took = mono_ms() - t0;
  listener_stop(&l);
  ASSERT_TRUE(ok); // a cancel, not an error
  ASSERT_TRUE(took < 5000);
  ASSERT_EQ_INT(count_entries(spool), 0);
  free(l.d);
  rm_dir(spool);
}

TEST(hbp_spool_cleanup) {
  char spool[512];
  make_tmpdir(spool, sizeof spool);
  char nested[600];
  snprintf(nested, sizeof nested, "%s/sub", spool);
  brj_hbp_settings_t s = settings(NULL);

  // abort, with the spool dir created on demand.
  brj_hbp_cfg_t c = cfg_for(nested, closed_port());
  brj_hbp_job_t *j = brj_hbp_begin(&c, &s, 1, true);
  ASSERT_TRUE(j);
  ASSERT_EQ_INT(count_entries(nested), 1);
  ASSERT_TRUE(add_page(j, 1, 48, 40, 48, 0, IN_W, INK_BLACK));
  brj_hbp_abort(j);
  ASSERT_EQ_INT(count_entries(nested), 0);

  // failed finish.
  j = brj_hbp_begin(&c, &s, 1, true);
  ASSERT_TRUE(j);
  ASSERT_TRUE(add_page(j, 1, 48, 40, 48, 0, IN_W, INK_BLACK));
  ASSERT_TRUE(!brj_hbp_finish(j, NULL, 0));
  ASSERT_EQ_INT(count_entries(nested), 0);

  // a job with no pages fails without sending.
  j = brj_hbp_begin(&c, &s, 1, true);
  ASSERT_TRUE(j);
  char err[256] = "";
  ASSERT_TRUE(!brj_hbp_finish(j, err, sizeof err));
  ASSERT_TRUE(strstr(err, "no pages") != NULL);
  ASSERT_EQ_INT(count_entries(nested), 0);

  // good finish.
  listener_t l;
  listener_start(&l, 0);
  c = cfg_for(nested, l.port);
  j = brj_hbp_begin(&c, &s, 1, true);
  ASSERT_TRUE(j);
  ASSERT_TRUE(add_page(j, 1, 48, 40, 48, 0, IN_W, INK_BLACK));
  ASSERT_TRUE(brj_hbp_finish(j, NULL, 0));
  listener_stop(&l);
  ASSERT_EQ_INT(count_entries(nested), 0);
  free(l.d);
  rm_dir(nested);
  rm_dir(spool);
}

// The noise runs on: the same page looks different the second time, but not
// in a job of its own (Brother's driver behaves so).
TEST(second_page_depends_on_first) {
  char spool[512];
  make_tmpdir(spool, sizeof spool);
  listener_t l[2];
  hbpd_job_t p[2];
  for (int i = 0; i < 2; i++) {
    listener_start(&l[i], 0);
    brj_hbp_settings_t s = settings(NULL);
    brj_hbp_cfg_t c = cfg_for(spool, l[i].port);
    brj_hbp_job_t *j = brj_hbp_begin(&c, &s, 1, true);
    for (int k = 0; k < 2; k++)
      ASSERT_TRUE(add_page(j, 1, 100, 40, 80, 100, 900, INK_NOISE));
    ASSERT_TRUE(brj_hbp_finish(j, NULL, 0));
    listener_stop(&l[i]);
    ASSERT_TRUE(parse(&l[i], &p[i]));
  }
  ASSERT_EQ_INT(l[0].n, l[1].n);
  ASSERT_TRUE(memcmp(l[0].d, l[1].d, l[0].n) == 0);
  const hbpd_pass_t *a = p[0].pages[0].passes, *b = p[0].pages[1].passes;
  bool same = true;
  for (unsigned i = 0; i < a->slots; i++)
    if (a->row_len[i] != b->row_len[i] ||
        (a->row_len[i] && memcmp(a->rows[i], b->rows[i], a->row_len[i])))
      same = false;
  ASSERT_TRUE(!same);
  for (int i = 0; i < 2; i++) {
    hbpd_free(&p[i]);
    free(l[i].d);
  }
  rm_dir(spool);
}

// Page geometry the pipeline can't take is refused, not crashed on.
TEST(hbp_job_bad_header) {
  char spool[512];
  make_tmpdir(spool, sizeof spool);
  brj_hbp_settings_t s = settings(NULL);
  brj_hbp_cfg_t c = cfg_for(spool, closed_port());
  brj_hbp_job_t *j = brj_hbp_begin(&c, &s, 1, true);
  ASSERT_TRUE(j);
  cups_page_header2_t h = header(8);
  h.HWResolution[0] = 600; // unequal x/y resolution
  ASSERT_TRUE(!brj_hbp_start_page(j, &h, 1));
  char err[256] = "";
  ASSERT_TRUE(!brj_hbp_finish(j, err, sizeof err));
  ASSERT_TRUE(strstr(err, "resolution") != NULL);
  ASSERT_EQ_INT(count_entries(spool), 0);
  rm_dir(spool);
}

RUN_TESTS()
