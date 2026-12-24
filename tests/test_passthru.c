// SPDX-License-Identifier: GPL-3.0-or-later
#define _POSIX_C_SOURCE 200809L
#include "blocked_connect.h"
#include "test.h"
#include "passthru.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

// ---- helpers -------------------------------------------------------------

static int free_port(void) {
  int fd = socket(AF_INET, SOCK_STREAM, 0);
  struct sockaddr_in a = {.sin_family = AF_INET,
                          .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
  socklen_t len = sizeof(a);
  if (fd < 0 || bind(fd, (struct sockaddr *)&a, sizeof(a)) != 0 ||
      getsockname(fd, (struct sockaddr *)&a, &len) != 0) {
    if (fd >= 0)
      close(fd);
    return -1;
  }
  close(fd);
  return ntohs(a.sin_port);
}

static void make_tmpdir(char *buf, size_t len) {
  const char *t = getenv("TMPDIR");
  snprintf(buf, len, "%s/brj-test-XXXXXX", t && *t ? t : "/tmp");
  if (!mkdtemp(buf))
    buf[0] = '\0';
}

// Counts directory entries other than . and .. (non-recursive).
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

// Removes dir and everything below it.
static void rm_rf(const char *dir) {
  DIR *d = opendir(dir);
  if (d) {
    struct dirent *e;
    while ((e = readdir(d))) {
      if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
        continue;
      char p[1024];
      snprintf(p, sizeof(p), "%s/%s", dir, e->d_name);
      struct stat st;
      if (lstat(p, &st) == 0 && S_ISDIR(st.st_mode))
        rm_rf(p);
      else
        unlink(p);
    }
    closedir(d);
  }
  rmdir(dir);
}

// Finds the first regular file ending in suffix below dir (recursive).
static bool find_file(const char *dir, const char *suffix, char *out, size_t len) {
  DIR *d = opendir(dir);
  if (!d)
    return false;
  bool found = false;
  struct dirent *e;
  while (!found && (e = readdir(d))) {
    if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
      continue;
    char p[1024];
    snprintf(p, sizeof(p), "%s/%s", dir, e->d_name);
    struct stat st;
    if (lstat(p, &st) != 0)
      continue;
    size_t n = strlen(p), s = strlen(suffix);
    if (S_ISDIR(st.st_mode))
      found = find_file(p, suffix, out, len);
    else if (S_ISREG(st.st_mode) && st.st_size > 0 && n >= s &&
             !strcmp(p + n - s, suffix)) {
      snprintf(out, len, "%s", p);
      found = true;
    }
  }
  closedir(d);
  return found;
}

static void sleep_ms(long ms) {
  struct timespec ts = {ms / 1000, (ms % 1000) * 1000000L};
  nanosleep(&ts, NULL);
}

static long long now_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

// --- bare IPP-over-HTTP fake: accepts a Print-Job body, then drops the link
// before sending any response, so the caller cannot know whether it printed.
typedef struct {
  int lfd, port;
  pthread_t th;
  atomic_int connections;
  long body_bytes;
  int reply_delay_ms;
} fake_http_t;

static void *fake_http_main(void *arg) {
  fake_http_t *f = arg;
  int c = accept(f->lfd, NULL, NULL);
  if (c < 0)
    return NULL;
  atomic_fetch_add(&f->connections, 1);
  char hdr[8192];
  size_t n = 0;
  while (n < sizeof hdr - 1) {
    ssize_t r = recv(c, hdr + n, 1, 0);
    if (r <= 0)
      break;
    n++;
    if (n >= 4 && !memcmp(hdr + n - 4, "\r\n\r\n", 4))
      break;
  }
  hdr[n] = '\0';
  long content = -1;
  char *p = strstr(hdr, "Content-Length:");
  if (p)
    content = atol(p + 15);
  static const char cont[] = "HTTP/1.1 100 Continue\r\n\r\n";
  send(c, cont, sizeof cont - 1, MSG_NOSIGNAL);
  char buf[65536];
  long got = 0;
  while (content < 0 || got < content) {
    ssize_t r = recv(c, buf, sizeof buf, 0);
    if (r <= 0)
      break;
    got += r;
  }
  f->body_bytes = got;
  sleep_ms(f->reply_delay_ms);
  struct linger lg = {1, 0}; // reset instead of a clean half-close
  setsockopt(c, SOL_SOCKET, SO_LINGER, &lg, sizeof lg);
  close(c);
  return NULL;
}

static bool fake_http_start(fake_http_t *f, int reply_delay_ms) {
  memset(f, 0, sizeof *f);
  f->reply_delay_ms = reply_delay_ms;
  f->lfd = socket(AF_INET, SOCK_STREAM, 0);
  struct sockaddr_in a = {.sin_family = AF_INET,
                          .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
  socklen_t len = sizeof a;
  if (f->lfd < 0 || bind(f->lfd, (struct sockaddr *)&a, sizeof a) != 0 ||
      listen(f->lfd, 4) != 0 ||
      getsockname(f->lfd, (struct sockaddr *)&a, &len) != 0)
    return false;
  f->port = ntohs(a.sin_port);
  return pthread_create(&f->th, NULL, fake_http_main, f) == 0;
}

static void fake_http_stop(fake_http_t *f) {
  pthread_join(f->th, NULL);
  close(f->lfd);
}

static bool cancel_after_deadline(void *ctx) {
  return now_ms() >= *(const long long *)ctx;
}

static brj_passthru_job_t default_job(const char *sides) {
  brj_passthru_job_t job = {
      .job_name = "test", .user = "tester", .media = "iso_a4_210x297mm",
      .media_type = "stationery", .sides = sides, .color_mode = "color",
      .quality = IPP_QUALITY_NORMAL, .copies = 1};
  return job;
}

// 8x8 sRGB 8-bit PWG page header.
static cups_page_header2_t small_header(const char *sides) {
  cups_page_header2_t h;
  cupsRasterInitPWGHeader(&h, pwgMediaForPWG("iso_a4_210x297mm"), "srgb_8",
                          300, 300, sides, NULL);
  h.cupsWidth = 8;
  h.cupsHeight = 8;
  h.cupsBytesPerLine = 8 * 3;
  return h;
}

// Pixel value for (page, x, y): every pixel on every page is distinct.
static void pixel(unsigned page, unsigned x, unsigned y, unsigned char *px) {
  px[0] = (unsigned char)page;
  px[1] = (unsigned char)x;
  px[2] = (unsigned char)y;
}

static bool write_small_page(brj_passthru_t *p, const char *sides, unsigned page) {
  cups_page_header2_t h = small_header(sides);
  if (!brj_passthru_start_page(p, &h, page))
    return false;
  unsigned char line[24];
  for (unsigned y = 0; y < 8; y++) {
    for (unsigned x = 0; x < 8; x++)
      pixel(page, x, y, line + x * 3);
    if (!brj_passthru_write_line(p, y, line))
      return false;
  }
  return brj_passthru_end_page(p);
}

// ---- tests ---------------------------------------------------------------

TEST(passthru_media_type_map) {
  ASSERT_TRUE(brj_passthru_media_type(NULL) == NULL);
  ASSERT_EQ_STR(brj_passthru_media_type("stationery"), "stationery");
  ASSERT_EQ_STR(brj_passthru_media_type("stationery-heavyweight"), "stationery");
  ASSERT_EQ_STR(brj_passthru_media_type("stationery-inkjet"), "stationery-inkjet");
  ASSERT_EQ_STR(brj_passthru_media_type("photographic-matte"), "stationery-inkjet");
  ASSERT_EQ_STR(brj_passthru_media_type("photographic-glossy"), "photographic-glossy");
  ASSERT_EQ_STR(brj_passthru_media_type("photographic-high-gloss"), "photographic-glossy");
  ASSERT_EQ_STR(brj_passthru_media_type("transparency"), "stationery-inkjet");
  ASSERT_EQ_STR(brj_passthru_media_type("labels"), "stationery");
}

TEST(passthru_retry_policy) {
  ASSERT_TRUE(brj_passthru_should_retry(IPP_STATUS_ERROR_BUSY));
  ASSERT_TRUE(brj_passthru_should_retry(IPP_STATUS_ERROR_SERVICE_UNAVAILABLE));
  ASSERT_TRUE(brj_passthru_should_retry(IPP_STATUS_ERROR_TEMPORARY));
  ASSERT_TRUE(!brj_passthru_should_retry(IPP_STATUS_ERROR_DOCUMENT_FORMAT_NOT_SUPPORTED));
  ASSERT_TRUE(!brj_passthru_should_retry(IPP_STATUS_ERROR_BAD_REQUEST));
  ASSERT_TRUE(!brj_passthru_should_retry(IPP_STATUS_OK));
}

TEST(passthru_unreachable) {
  char spool[512];
  make_tmpdir(spool, sizeof(spool));
  ASSERT_TRUE(spool[0]);
  int port = free_port();
  ASSERT_TRUE(port > 0);

  brj_passthru_cfg_t cfg = {.host = "127.0.0.1", .port = port,
                            .resource = "/ipp/print", .spool_dir = spool,
                            .max_attempts = 3, .retry_delay_ms = 0};
  brj_passthru_job_t job = default_job("one-sided");
  brj_passthru_t *p = brj_passthru_begin(&cfg, &job);
  ASSERT_TRUE(p != NULL);
  ASSERT_TRUE(write_small_page(p, "one-sided", 1));
  char err[256] = "";
  bool ok = brj_passthru_finish(p, err, sizeof(err));
  rm_rf(spool);
  ASSERT_TRUE(!ok);
  if (!strstr(err, "3 attempts"))
    TEST_FAIL_("errbuf lacks \"3 attempts\": \"%s\"", err);
}

TEST(passthru_spool_cleanup) {
  char spool[512];
  make_tmpdir(spool, sizeof(spool));
  ASSERT_TRUE(spool[0]);
  int port = free_port();
  ASSERT_TRUE(port > 0);
  brj_passthru_cfg_t cfg = {.host = "127.0.0.1", .port = port,
                            .resource = "/ipp/print", .spool_dir = spool,
                            .max_attempts = 1, .retry_delay_ms = 0};
  brj_passthru_job_t job = default_job("one-sided");

  // finish (unreachable) leaves nothing behind.
  brj_passthru_t *p = brj_passthru_begin(&cfg, &job);
  ASSERT_TRUE(p != NULL);
  ASSERT_TRUE(write_small_page(p, "one-sided", 1));
  ASSERT_TRUE(count_entries(spool) >= 1); // the spool file exists mid-job
  char err[256];
  brj_passthru_finish(p, err, sizeof(err));
  int after_finish = count_entries(spool);

  // abort after one page leaves nothing behind.
  p = brj_passthru_begin(&cfg, &job);
  ASSERT_TRUE(p != NULL);
  ASSERT_TRUE(write_small_page(p, "one-sided", 1));
  brj_passthru_abort(p);
  int after_abort = count_entries(spool);

  // spool_dir is created if missing.
  char nested[600];
  snprintf(nested, sizeof(nested), "%s/a/b", spool);
  cfg.spool_dir = nested;
  p = brj_passthru_begin(&cfg, &job);
  bool created = p != NULL && count_entries(nested) >= 0;
  brj_passthru_abort(p);

  rm_rf(spool);
  ASSERT_EQ_INT(after_finish, 0);
  ASSERT_EQ_INT(after_abort, 0);
  ASSERT_TRUE(created);
}

static bool in_path(const char *prog) {
  const char *path = getenv("PATH");
  if (!path)
    return false;
  char buf[4096];
  snprintf(buf, sizeof(buf), "%s", path);
  for (char *save = NULL, *dir = strtok_r(buf, ":", &save); dir;
       dir = strtok_r(NULL, ":", &save)) {
    char p[4200];
    snprintf(p, sizeof(p), "%s/%s", dir, prog);
    if (access(p, X_OK) == 0)
      return true;
  }
  return false;
}

static bool wait_for_port(int port, long timeout_ms) {
  for (long t = 0; t < timeout_ms; t += 100) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons((uint16_t)port),
                            .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    bool ok = connect(fd, (struct sockaddr *)&a, sizeof(a)) == 0;
    close(fd);
    if (ok)
      return true;
    sleep_ms(100);
  }
  return false;
}

// Sends a two-page job with the given sides to an ippeveprinter fake and
// reads back the first pixel of each page. page_arg is passed to
// start_page for every page (as PAPPL does for image jobs) when nonzero;
// otherwise pages are numbered 1, 2. Returns false and sets *skipped when
// ippeveprinter is missing.
typedef struct {
  bool ok;
  char err[256];
  unsigned pages, w2, h2;
  unsigned char first[2][3];
  unsigned duplex[2], tumble[2];
  int spool_left;
} fake_result_t;

static bool run_fake_job(const char *sides, unsigned page_arg, fake_result_t *r,
                         bool *skipped) {
  memset(r, 0, sizeof(*r));
  *skipped = false;
  // It exits at once when Avahi isn't running.
  if (!in_path("ippeveprinter") || access("/run/avahi-daemon/socket", F_OK) != 0) {
    *skipped = true;
    return false;
  }
  char out[512], spool[512];
  make_tmpdir(out, sizeof(out));
  make_tmpdir(spool, sizeof(spool));
  int port = free_port();
  if (!out[0] || !spool[0] || port <= 0)
    return false;
  char portstr[16];
  snprintf(portstr, sizeof(portstr), "%d", port);

  pid_t pid = fork();
  if (pid == 0) {
    int devnull = open("/dev/null", O_RDWR);
    dup2(devnull, 1);
    dup2(devnull, 2);
    execlp("ippeveprinter", "ippeveprinter", "-p", portstr, "-n", "localhost",
           "-2", "-f", "image/pwg-raster", "-d", out, "-k", "-r", "off",
           "Fake J470", (char *)NULL);
    _exit(127);
  }
  if (pid < 0)
    return false;

  bool up = wait_for_port(port, 10000);
  if (up) {
    brj_passthru_cfg_t cfg = {.host = "localhost", .port = port,
                              .resource = "/ipp/print", .spool_dir = spool,
                              .max_attempts = 3, .retry_delay_ms = 0};
    brj_passthru_job_t job = default_job(sides);
    brj_passthru_t *p = brj_passthru_begin(&cfg, &job);
    // Pixel content always encodes the real page (1, 2). PAPPL's page header
    // does not carry the job's sides, so the pass-through layer must stamp it.
    r->ok = p;
    for (unsigned pg = 1; r->ok && pg <= 2; pg++) {
      cups_page_header2_t h = small_header("one-sided");
      r->ok = brj_passthru_start_page(p, &h, page_arg ? page_arg : pg);
      unsigned char line[24];
      for (unsigned y = 0; r->ok && y < 8; y++) {
        for (unsigned x = 0; x < 8; x++)
          pixel(pg, x, y, line + x * 3);
        r->ok = brj_passthru_write_line(p, y, line);
      }
      r->ok = r->ok && brj_passthru_end_page(p);
    }
    if (p)
      r->ok = brj_passthru_finish(p, r->err, sizeof(r->err)) && r->ok;
  } else {
    snprintf(r->err, sizeof(r->err), "fake did not come up");
  }

  char file[1024] = "";
  bool have_file = false;
  for (int i = 0; r->ok && i < 100 && !have_file; i++) {
    have_file = find_file(out, ".pwg", file, sizeof(file));
    if (!have_file)
      sleep_ms(100);
  }
  if (have_file) {
    int fd = open(file, O_RDONLY);
    cups_raster_t *ras = cupsRasterOpen(fd, CUPS_RASTER_READ);
    cups_page_header2_t h;
    unsigned char line[24];
    while (ras && cupsRasterReadHeader2(ras, &h)) {
      r->pages++;
      if (r->pages <= 2) {
        r->duplex[r->pages - 1] = h.Duplex;
        r->tumble[r->pages - 1] = h.Tumble;
      }
      for (unsigned y = 0; y < h.cupsHeight; y++) {
        if (cupsRasterReadPixels(ras, line, h.cupsBytesPerLine) == 0)
          break;
        if (y == 0 && r->pages <= 2)
          memcpy(r->first[r->pages - 1], line, 3);
      }
      if (r->pages == 2) {
        r->w2 = h.cupsWidth;
        r->h2 = h.cupsHeight;
      }
    }
    cupsRasterClose(ras);
    close(fd);
  } else if (r->ok) {
    r->ok = false;
    snprintf(r->err, sizeof(r->err), "no output file from the fake");
  }

  kill(pid, SIGTERM);
  waitpid(pid, NULL, 0);
  r->spool_left = count_entries(spool);
  rm_rf(out);
  rm_rf(spool);
  return true;
}

// The first pixel of a page as written: (page, 0, 0); rotated: (page, 7, 7).
static void expect_first(const unsigned char *got, unsigned page, bool rotated) {
  unsigned char want[3];
  pixel(page, rotated ? 7 : 0, rotated ? 7 : 0, want);
  if (memcmp(got, want, 3) != 0)
    TEST_FAIL_("page %u first pixel %u,%u,%u, want %u,%u,%u (%s)", page,
               got[0], got[1], got[2], want[0], want[1], want[2],
               rotated ? "rotated" : "upright");
}

TEST(passthru_to_fake_long_edge) {
  fake_result_t r;
  bool skipped;
  bool ran = run_fake_job("two-sided-long-edge", 0, &r, &skipped);
  if (skipped) {
    printf("  skip: needs ippeveprinter and a running Avahi\n");
    return;
  }
  ASSERT_TRUE(ran);
  if (!r.ok)
    TEST_FAIL_("job failed: %s", r.err);
  ASSERT_EQ_INT(r.pages, 2);
  ASSERT_EQ_INT(r.w2, 8);
  ASSERT_EQ_INT(r.h2, 8);
  // The PWG header itself must say duplex: the device trusts it over sides.
  ASSERT_EQ_INT(r.duplex[0], 1);
  ASSERT_EQ_INT(r.duplex[1], 1);
  ASSERT_EQ_INT(r.tumble[0], 0);
  ASSERT_EQ_INT(r.tumble[1], 0);
  // PWG sheet-back=Rotated: long-edge back sides are rotated, fronts not.
  expect_first(r.first[0], 1, false);
  expect_first(r.first[1], 2, true);
  ASSERT_EQ_INT(r.spool_left, 0);
}

TEST(passthru_to_fake_short_edge) {
  fake_result_t r;
  bool skipped;
  bool ran = run_fake_job("two-sided-short-edge", 0, &r, &skipped);
  if (skipped) {
    printf("  skip: needs ippeveprinter and a running Avahi\n");
    return;
  }
  ASSERT_TRUE(ran);
  if (!r.ok)
    TEST_FAIL_("job failed: %s", r.err);
  ASSERT_EQ_INT(r.pages, 2);
  ASSERT_EQ_INT(r.duplex[0], 1);
  ASSERT_EQ_INT(r.duplex[1], 1);
  ASSERT_EQ_INT(r.tumble[0], 1);
  ASSERT_EQ_INT(r.tumble[1], 1);
  // Short edge (tumble) with sheet-back=Rotated: nothing is rotated.
  expect_first(r.first[0], 1, false);
  expect_first(r.first[1], 2, false);
}

TEST(passthru_parity_ignores_caller_page_number) {
  // PAPPL passes page 0 for every copy of an image job; libbrj must count
  // pages itself so the second sheet side is still rotated.
  fake_result_t r;
  bool skipped;
  bool ran = run_fake_job("two-sided-long-edge", 1, &r, &skipped);
  if (skipped) {
    printf("  skip: needs ippeveprinter and a running Avahi\n");
    return;
  }
  ASSERT_TRUE(ran);
  if (!r.ok)
    TEST_FAIL_("job failed: %s", r.err);
  ASSERT_EQ_INT(r.pages, 2);
  ASSERT_EQ_INT(r.duplex[0], 1);
  ASSERT_EQ_INT(r.duplex[1], 1);
  expect_first(r.first[0], 1, false);
  expect_first(r.first[1], 2, true);
}

TEST(passthru_lost_response_after_body) {
  char spool[512];
  make_tmpdir(spool, sizeof spool);
  fake_http_t f;
  ASSERT_TRUE(fake_http_start(&f, 0));
  brj_passthru_cfg_t cfg = {.host = "127.0.0.1", .port = f.port,
                            .resource = "/ipp/print", .spool_dir = spool,
                            .max_attempts = 3, .retry_delay_ms = 0};
  brj_passthru_job_t job = default_job("one-sided");
  brj_passthru_t *p = brj_passthru_begin(&cfg, &job);
  ASSERT_TRUE(p);
  cups_page_header2_t h = small_header("one-sided");
  ASSERT_TRUE(brj_passthru_start_page(p, &h, 1));
  unsigned char line[24] = {0};
  for (unsigned y = 0; y < 8; y++)
    ASSERT_TRUE(brj_passthru_write_line(p, y, line));
  ASSERT_TRUE(brj_passthru_end_page(p));
  char err[256] = "";
  bool ok = brj_passthru_finish(p, err, sizeof err);
  fake_http_stop(&f);
  ASSERT_TRUE(!ok);
  ASSERT_TRUE(f.body_bytes > 0);
  ASSERT_EQ_INT(atomic_load(&f.connections), 1); // never risk a reprint
  ASSERT_TRUE(strstr(err, "check the printout") != NULL);
  ASSERT_EQ_INT(count_entries(spool), 0);
  rm_rf(spool);
}

TEST(passthru_cancel_while_awaiting_reply) {
  char spool[512];
  make_tmpdir(spool, sizeof spool);
  fake_http_t f;
  ASSERT_TRUE(fake_http_start(&f, 1800));
  long long cancel_at = now_ms() + 400;
  brj_passthru_cfg_t cfg = {.host = "127.0.0.1", .port = f.port,
                            .resource = "/ipp/print", .spool_dir = spool,
                            .max_attempts = 3, .canceled = cancel_after_deadline,
                            .cancel_ctx = &cancel_at};
  brj_passthru_job_t job = default_job("one-sided");
  brj_passthru_t *p = brj_passthru_begin(&cfg, &job);
  ASSERT_TRUE(p);
  ASSERT_TRUE(write_small_page(p, "one-sided", 1));
  char err[256] = "";
  long long start = now_ms();
  bool ok = brj_passthru_finish(p, err, sizeof err);
  long long elapsed = now_ms() - start;
  fake_http_stop(&f);
  int remaining = count_entries(spool);
  rm_rf(spool);

  ASSERT_TRUE(!ok);
  ASSERT_TRUE(elapsed < 1200);
  ASSERT_TRUE(strstr(err, "check the printout") != NULL);
  ASSERT_TRUE(f.body_bytes > 0);
  ASSERT_EQ_INT(atomic_load(&f.connections), 1);
  ASSERT_EQ_INT(remaining, 0);
}

TEST(passthru_cancel_during_retry_wait) {
  char spool[512];
  make_tmpdir(spool, sizeof spool);
  long long cancel_at = now_ms() + 250;
  brj_passthru_cfg_t cfg = {.host = "127.0.0.1", .port = free_port(),
                            .resource = "/ipp/print", .spool_dir = spool,
                            .max_attempts = 3, .retry_delay_ms = 2000,
                            .canceled = cancel_after_deadline,
                            .cancel_ctx = &cancel_at};
  brj_passthru_job_t job = default_job("one-sided");
  brj_passthru_t *p = brj_passthru_begin(&cfg, &job);
  ASSERT_TRUE(p);
  cups_page_header2_t h = small_header("one-sided");
  ASSERT_TRUE(brj_passthru_start_page(p, &h, 1));
  unsigned char line[24] = {0};
  for (unsigned y = 0; y < 8; y++)
    ASSERT_TRUE(brj_passthru_write_line(p, y, line));
  ASSERT_TRUE(brj_passthru_end_page(p));
  long long t0 = now_ms();
  ASSERT_TRUE(brj_passthru_finish(p, NULL, 0)); // a cancel, not an error
  ASSERT_TRUE(now_ms() - t0 < 1200);
  ASSERT_EQ_INT(count_entries(spool), 0);
  rm_rf(spool);
}

TEST(passthru_cancel_during_connect) {
  int filler, port;
  int listener = blocked_connect_listener(&filler, &port);
  ASSERT_TRUE(listener >= 0);
  char spool[512];
  make_tmpdir(spool, sizeof spool);
  long long cancel_at = 0;
  brj_passthru_cfg_t cfg = {.host = "127.0.0.1", .port = port,
                            .resource = "/ipp/print", .spool_dir = spool,
                            .max_attempts = 3, .canceled = cancel_after_deadline,
                            .cancel_ctx = &cancel_at};
  brj_passthru_job_t job = default_job("one-sided");
  brj_passthru_t *p = brj_passthru_begin(&cfg, &job);
  ASSERT_TRUE(p);
  ASSERT_TRUE(write_small_page(p, "one-sided", 1));
  char err[256] = "";
  long long start = now_ms();
  cancel_at = start + 200;
  bool ok = brj_passthru_finish(p, err, sizeof err);
  long long elapsed = now_ms() - start;
  int remaining = count_entries(spool);
  close(filler);
  close(listener);
  rm_rf(spool);
  ASSERT_TRUE(ok);
  ASSERT_TRUE(elapsed < 1200);
  ASSERT_EQ_STR(err, "");
  ASSERT_EQ_INT(remaining, 0);
}

RUN_TESTS()
