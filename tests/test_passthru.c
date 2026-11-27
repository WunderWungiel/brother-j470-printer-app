#define _POSIX_C_SOURCE 200809L
#include "test.h"
#include "passthru.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdlib.h>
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

TEST(passthru_to_fake) {
  if (!in_path("ippeveprinter")) {
    printf("  skip: ippeveprinter not in PATH\n");
    return;
  }
  char out[512], spool[512];
  make_tmpdir(out, sizeof(out));
  make_tmpdir(spool, sizeof(spool));
  ASSERT_TRUE(out[0] && spool[0]);
  int port = free_port();
  ASSERT_TRUE(port > 0);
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
  ASSERT_TRUE(pid > 0);

  bool up = wait_for_port(port, 10000);
  bool ok = false;
  char err[256] = "";
  if (up) {
    brj_passthru_cfg_t cfg = {.host = "localhost", .port = port,
                              .resource = "/ipp/print", .spool_dir = spool,
                              .max_attempts = 3, .retry_delay_ms = 0};
    brj_passthru_job_t job = default_job("two-sided-long-edge");
    brj_passthru_t *p = brj_passthru_begin(&cfg, &job);
    ok = p && write_small_page(p, "two-sided-long-edge", 1) &&
         write_small_page(p, "two-sided-long-edge", 2);
    if (p)
      ok = brj_passthru_finish(p, err, sizeof(err)) && ok;
  }

  char file[1024] = "";
  bool have_file = false;
  for (int i = 0; ok && i < 100 && !have_file; i++) {
    have_file = find_file(out, ".pwg", file, sizeof(file));
    if (!have_file)
      sleep_ms(100);
  }

  unsigned pages = 0, w2 = 0, h2 = 0;
  unsigned char first2[3] = {0};
  if (have_file) {
    int fd = open(file, O_RDONLY);
    cups_raster_t *ras = cupsRasterOpen(fd, CUPS_RASTER_READ);
    cups_page_header2_t h;
    unsigned char line[24];
    while (ras && cupsRasterReadHeader2(ras, &h)) {
      pages++;
      for (unsigned y = 0; y < h.cupsHeight; y++) {
        if (cupsRasterReadPixels(ras, line, h.cupsBytesPerLine) == 0)
          break;
        if (pages == 2 && y == 0)
          memcpy(first2, line, 3);
      }
      if (pages == 2) {
        w2 = h.cupsWidth;
        h2 = h.cupsHeight;
      }
    }
    cupsRasterClose(ras);
    close(fd);
  }

  kill(pid, SIGTERM);
  waitpid(pid, NULL, 0);
  int spool_left = count_entries(spool);
  rm_rf(out);
  rm_rf(spool);

  ASSERT_TRUE(up);
  if (!ok)
    TEST_FAIL_("finish failed: %s", err);
  ASSERT_TRUE(have_file);
  ASSERT_EQ_INT(pages, 2);
  ASSERT_EQ_INT(w2, 8);
  ASSERT_EQ_INT(h2, 8);
  unsigned char last2[3];
  pixel(2, 7, 7, last2); // last pixel written for page 2
  ASSERT_EQ_INT(first2[0], last2[0]);
  ASSERT_EQ_INT(first2[1], last2[1]);
  ASSERT_EQ_INT(first2[2], last2[2]);
  ASSERT_EQ_INT(spool_left, 0);
}

RUN_TESTS()
