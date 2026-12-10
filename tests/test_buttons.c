// SPDX-License-Identifier: GPL-3.0-or-later
#define _POSIX_C_SOURCE 200809L
#include "buttons.h"
#include "devlock.h"
#include "test.h"

#include <arpa/inet.h>
#include <dirent.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <unistd.h>

static int64_t now_ms(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return t.tv_sec * INT64_C(1000) + t.tv_nsec / 1000000;
}

static void pause_ms(int ms) {
  struct timespec duration = {ms / 1000, (ms % 1000) * 1000000L};
  nanosleep(&duration, NULL);
}

static struct sockaddr_in address(const char *ip, int port) {
  struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(port)};
  inet_pton(AF_INET, ip, &a.sin_addr);
  return a;
}

static int bind_local(const char *ip, int *port) {
  int fd = socket(AF_INET, SOCK_DGRAM, 0);
  struct sockaddr_in a = address(ip, *port);
  socklen_t len = sizeof(a);
  if (fd < 0)
    return -1;
  if (bind(fd, (struct sockaddr *)&a, len) || getsockname(fd, (struct sockaddr *)&a, &len)) {
    close(fd);
    return -1;
  }
  *port = ntohs(a.sin_port);
  return fd;
}

typedef struct {
  uint8_t bytes[1024];
  size_t len;
  int64_t at;
} request_t;

typedef struct {
  int fd;
  bool silent;
  atomic_bool done, wrong_id;
  atomic_int count;
  request_t requests[16];
  pthread_t thread;
} fake_t;

static size_t ber_content(const uint8_t *msg, size_t offset, size_t len, size_t *value_len) {
  if (offset > len || len - offset < 2)
    return len;
  unsigned n = msg[offset + 1];
  offset += 2;
  if (n >= 128) {
    unsigned width = n - 128;
    if (width < 1 || width > 2 || width > len - offset)
      return len;
    n = 0;
    while (width--)
      n = (n << 8) | msg[offset++];
  }
  if (n > len - offset)
    return len;
  *value_len = n;
  return offset;
}

static size_t pdu_offset(const uint8_t *msg, size_t len) {
  size_t n = 0;
  size_t version = ber_content(msg, 0, len, &n);
  size_t value = ber_content(msg, version, len, &n);
  if (value == len)
    return len;
  value = ber_content(msg, value + n, len, &n);
  return value == len ? len : value + n;
}

static void *fake_device(void *ctx) {
  fake_t *f = ctx;
  struct pollfd poller = {.fd = f->fd, .events = POLLIN};
  while (!atomic_load(&f->done)) {
    if (poll(&poller, 1, 25) <= 0)
      continue;
    struct sockaddr_in from;
    socklen_t from_len = sizeof(from);
    request_t req;
    ssize_t n = recvfrom(f->fd, req.bytes, sizeof(req.bytes), 0,
                         (struct sockaddr *)&from, &from_len);
    if (n <= 0)
      continue;
    req.len = n;
    req.at = now_ms();
    int index = atomic_load(&f->count);
    if (index < (int)(sizeof(f->requests) / sizeof(*f->requests)))
      f->requests[index] = req;
    atomic_fetch_add(&f->count, 1);
    size_t pdu = pdu_offset(req.bytes, req.len);
    if (!f->silent && pdu < req.len && req.bytes[pdu] == 0xa3) {
      req.bytes[pdu] = 0xa2;
      if (atomic_load(&f->wrong_id)) {
        size_t id_len = 0;
        size_t pdu_start = ber_content(req.bytes, pdu, req.len, &id_len);
        size_t id = ber_content(req.bytes, pdu_start, req.len, &id_len);
        if (id < req.len && id_len)
          req.bytes[id + id_len - 1] ^= 1;
      }
      sendto(f->fd, req.bytes, req.len, 0, (struct sockaddr *)&from, from_len);
    }
  }
  return NULL;
}

static bool contains(const request_t *req, const char *text) {
  size_t len = strlen(text);
  for (size_t i = 0; i + len <= req->len; i++)
    if (!memcmp(req->bytes + i, text, len))
      return true;
  return false;
}

static atomic_int runs;
static bool get_host(void *ctx, char *buf, size_t len) {
  (void)ctx;
  return snprintf(buf, len, "127.0.0.1") < (int)len;
}

static brj_scan_result_t run(const brj_model_t *model, const char *host,
    const brj_scan_opts_t *opts, const brj_scan_request_t *request,
    brj_scan_page_fn page, void *ctx, char *err, size_t errlen) {
  (void)model;
  (void)host;
  (void)opts;
  (void)request;
  (void)page;
  (void)ctx;
  (void)err;
  (void)errlen;
  atomic_fetch_add(&runs, 1);
  return BRJ_SCAN_OK;
}

static brj_scan_result_t run_one_page_then_fail(const brj_model_t *model, const char *host,
    const brj_scan_opts_t *opts, const brj_scan_request_t *request,
    brj_scan_page_fn sink, void *ctx, char *err, size_t errlen) {
  (void)model;
  (void)host;
  (void)opts;
  (void)request;
  atomic_fetch_add(&runs, 1);
  const brj_scan_px_area_t area = {0, 0, 4, 1};
  const uint8_t row[] = {40, 80, 160, 240};
  brj_scan_chunk_t chunk = {BRJ_CHUNK_RAW_ROW, 0x40, 1, 0, row, sizeof(row), 12 + sizeof(row)};
  brj_scan_page_t *page = brj_scan_page_new(1, BRJ_SCAN_GRAY, 300, &area, false);
  bool ok = page && brj_scan_page_add(page, &chunk);
  if (ok)
    ok = brj_scan_page_finish(page) && sink && sink(ctx, page);
  brj_scan_page_free(page);
  snprintf(err, errlen, "read error");
  return ok ? BRJ_SCAN_ERR_IO : BRJ_SCAN_ERR_SINK;
}

static atomic_bool scan_entered;
static brj_scan_result_t run_until_canceled(const brj_model_t *model, const char *host,
    const brj_scan_opts_t *opts, const brj_scan_request_t *request,
    brj_scan_page_fn page, void *ctx, char *err, size_t errlen) {
  (void)model;
  (void)host;
  (void)request;
  (void)page;
  (void)ctx;
  (void)err;
  (void)errlen;
  atomic_fetch_add(&runs, 1);
  atomic_store(&scan_entered, true);
  while (!opts->canceled(opts->cancel_ctx))
    pause_ms(5);
  return BRJ_SCAN_ERR_CANCELED;
}

typedef struct {
  fake_t fake;
  int held_port;
  brj_buttons_t *buttons;
  brj_buttons_cfg_t cfg;
  brj_buttons_conf_t conf;
  atomic_bool busy_warn, pages_logged;
} fixture_t;

static void logger(void *ctx, int level, const char *msg) {
  fixture_t *f = ctx;
  if (level == 2 && strstr(msg, "scanner busy"))
    atomic_store(&f->busy_warn, true);
  if (level == 1 && strstr(msg, "1 page(s) saved"))
    atomic_store(&f->pages_logged, true);
}

static bool setup(fixture_t *f, bool silent, bool occupied) {
  *f = (fixture_t){.held_port = -1};
  atomic_store(&runs, 0);
  brj_buttons_cfg_default(&f->cfg);
  brj_buttons_conf_default(&f->conf, "/tmp", "brjtest");
  strcpy(f->conf.folder, "/tmp/brj-buttons-XXXXXX");
  if (!mkdtemp(f->conf.folder))
    return false;
  f->cfg.get_host = get_host;
  f->cfg.run = run;
  f->cfg.log = logger;
  f->cfg.log_ctx = f;
  f->cfg.snmp_port = 0;
  f->cfg.event_port = 0;
  f->fake.silent = silent;
  f->fake.fd = bind_local("127.0.0.1", &f->cfg.snmp_port);
  f->held_port = bind_local("0.0.0.0", &f->cfg.event_port);
  if (f->fake.fd >= 0 && f->held_port >= 0 &&
      pthread_create(&f->fake.thread, NULL, fake_device, &f->fake) == 0) {
    if (!occupied) {
      close(f->held_port);
      f->held_port = -1;
    }
    return true;
  }
  if (f->fake.fd >= 0)
    close(f->fake.fd);
  if (f->held_port >= 0)
    close(f->held_port);
  rmdir(f->conf.folder);
  return false;
}

static void cleanup(fixture_t *f) {
  brj_buttons_stop(f->buttons);
  atomic_store(&f->fake.done, true);
  pthread_join(f->fake.thread, NULL);
  close(f->fake.fd);
  if (f->held_port >= 0)
    close(f->held_port);
  rmdir(f->conf.folder);
}

static bool start(fixture_t *f) {
  f->buttons = brj_buttons_start(&f->cfg, &f->conf);
  if (f->buttons)
    return true;
  cleanup(f);
  return false;
}

static brj_buttons_state_t state(fixture_t *f) {
  brj_buttons_state_t s;
  brj_buttons_get_state(f->buttons, &s);
  return s;
}

static bool wait_state(fixture_t *f, brj_reg_state_t expected, int ms) {
  int64_t deadline = now_ms() + ms;
  do {
    if (state(f).reg == expected)
      return true;
    pause_ms(10);
  } while (now_ms() < deadline);
  return false;
}

static bool wait_requests(fixture_t *f, int count, int ms) {
  int64_t deadline = now_ms() + ms;
  do {
    if (atomic_load(&f->fake.count) >= count)
      return true;
    pause_ms(10);
  } while (now_ms() < deadline);
  return false;
}

static void empty_folder(const char *folder) {
  DIR *dir = opendir(folder);
  if (!dir)
    return;
  struct dirent *entry;
  char path[1024];
  while ((entry = readdir(dir))) {
    if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, ".."))
      continue;
    snprintf(path, sizeof(path), "%s/%s", folder, entry->d_name);
    unlink(path);
  }
  closedir(dir);
}

TEST(registers_on_start) {
  fixture_t f;
  ASSERT_TRUE(setup(&f, false, false));
  ASSERT_TRUE(start(&f));
  bool registered = wait_state(&f, BRJ_REG_OK, 2000);
  brj_buttons_state_t s = state(&f);
  cleanup(&f);
  ASSERT_TRUE(registered);
  ASSERT_EQ_INT(1, atomic_load(&f.fake.count));
  size_t n = 0;
  request_t first = f.fake.requests[0];
  size_t pdu = pdu_offset(first.bytes, first.len);
  size_t offset = ber_content(first.bytes, pdu, first.len, &n);
  for (int i = 0; i < 3; i++) {
    size_t value = ber_content(first.bytes, offset, first.len, &n);
    ASSERT_TRUE(value < first.len);
    offset = value + n;
  }
  size_t bindings = ber_content(first.bytes, offset, first.len, &n);
  size_t binding = ber_content(first.bytes, bindings, first.len, &n);
  ASSERT_TRUE(binding < first.len);
  first.len = binding + n;
  char expected[128];
  snprintf(expected, sizeof(expected), "USER=\"brjtest\";FUNC=IMAGE;HOST=127.0.0.1:%d;",
           f.cfg.event_port);
  ASSERT_TRUE(contains(&first, expected));
  ASSERT_EQ_STR("127.0.0.1", s.device_ip);
  ASSERT_EQ_STR("127.0.0.1", s.local_ip);
  ASSERT_TRUE(s.reg_time > 0);
}

TEST(reregisters_on_interval) {
  fixture_t f;
  ASSERT_TRUE(setup(&f, false, false));
  f.cfg.register_interval_s = 1;
  ASSERT_TRUE(start(&f));
  bool repeated = wait_requests(&f, 3, 3500);
  cleanup(&f);
  ASSERT_TRUE(repeated);
}

TEST(retries_on_no_reply) {
  fixture_t f;
  ASSERT_TRUE(setup(&f, true, false));
  f.cfg.reply_timeout_ms = 300;
  f.cfg.retry_interval_s = 1;
  ASSERT_TRUE(start(&f));
  pause_ms(1500);
  brj_reg_state_t reg = state(&f).reg;
  cleanup(&f);
  ASSERT_EQ_INT(BRJ_REG_NO_REPLY, reg);
  ASSERT_EQ_INT(3, atomic_load(&f.fake.count));
  request_t *req = f.fake.requests;
  for (int i = 1; i < 3; i++) {
    ASSERT_EQ_INT(req[0].len, req[i].len);
    ASSERT_TRUE(!memcmp(req[0].bytes, req[i].bytes, req[0].len));
    ASSERT_TRUE(req[i].at - req[i - 1].at >= 250);
    ASSERT_TRUE(req[i].at - req[i - 1].at <= 600);
  }
}

TEST(ignores_reply_with_wrong_request_id) {
  fixture_t f;
  ASSERT_TRUE(setup(&f, false, false));
  atomic_store(&f.fake.wrong_id, true);
  f.cfg.reply_timeout_ms = 150;
  f.cfg.retry_interval_s = 1;
  ASSERT_TRUE(start(&f));
  bool ignored = wait_state(&f, BRJ_REG_NO_REPLY, 1200);
  atomic_store(&f.fake.wrong_id, false);
  bool recovered = wait_state(&f, BRJ_REG_OK, 2000);
  cleanup(&f);
  ASSERT_TRUE(ignored);
  ASSERT_TRUE(recovered);
}

TEST(set_conf_reregisters_with_new_name) {
  fixture_t f;
  ASSERT_TRUE(setup(&f, false, false));
  ASSERT_TRUE(start(&f));
  bool registered = wait_state(&f, BRJ_REG_OK, 2000);
  strcpy(f.conf.lcd_name, "other");
  brj_buttons_set_conf(f.buttons, &f.conf);
  bool updated = wait_requests(&f, 2, 1000);
  cleanup(&f);
  ASSERT_TRUE(registered);
  ASSERT_TRUE(updated);
  ASSERT_TRUE(contains(&f.fake.requests[1], "USER=\"other\""));
}

TEST(disabled_sends_nothing) {
  fixture_t f;
  ASSERT_TRUE(setup(&f, false, false));
  f.conf.enabled = false;
  ASSERT_TRUE(start(&f));
  pause_ms(1500);
  brj_reg_state_t reg = state(&f).reg;
  cleanup(&f);
  ASSERT_EQ_INT(BRJ_REG_OFF, reg);
  ASSERT_EQ_INT(0, atomic_load(&f.fake.count));
}

static bool send_event(int fd, int event_port, const char *user) {
  uint8_t buf[256] = {2, 0, 0, '0'};
  int n = snprintf((char *)buf + 4, sizeof(buf) - 4,
      "TYPE=BR;BUTTON=SCAN;USER=\"%s\";FUNC=FILE;APPNUM=5;SEQ=7;", user);
  buf[2] = n + 5;
  struct sockaddr_in to = address("127.0.0.1", event_port);
  return sendto(fd, buf, n + 4, 0, (struct sockaddr *)&to, sizeof(to)) == n + 4;
}

TEST(duplicate_event_runs_once) {
  fixture_t f;
  ASSERT_TRUE(setup(&f, false, false));
  ASSERT_TRUE(start(&f));
  bool registered = wait_state(&f, BRJ_REG_OK, 2000);
  int port = 0, fd = bind_local("127.0.0.1", &port);
  bool sent = fd >= 0 && send_event(fd, f.cfg.event_port, "brjtest");
  int64_t deadline = now_ms() + 1000;
  while (sent && (!atomic_load(&runs) || state(&f).scanning) && now_ms() < deadline)
    pause_ms(10);
  bool completed = atomic_load(&runs) == 1 && !state(&f).scanning;
  bool repeated = fd >= 0 && send_event(fd, f.cfg.event_port, "brjtest");
  pause_ms(200);
  brj_buttons_state_t s = state(&f);
  if (fd >= 0)
    close(fd);
  cleanup(&f);
  ASSERT_TRUE(registered && sent && completed && repeated);
  ASSERT_EQ_INT(1, atomic_load(&runs));
  ASSERT_TRUE(s.press_seen);
  ASSERT_EQ_INT(BRJ_SKEY_FILE, s.last_func);
  ASSERT_EQ_INT(BRJ_SCAN_OK, s.last_result);
}

static void expect_ignored(const char *ip, const char *name) {
  fixture_t f;
  ASSERT_TRUE(setup(&f, false, false));
  ASSERT_TRUE(start(&f));
  bool registered = wait_state(&f, BRJ_REG_OK, 2000);
  int port = 0, fd = bind_local(ip, &port);
  bool sent = fd >= 0 && send_event(fd, f.cfg.event_port, name);
  pause_ms(200);
  brj_buttons_state_t s = state(&f);
  if (fd >= 0)
    close(fd);
  cleanup(&f);
  ASSERT_TRUE(registered && sent);
  ASSERT_EQ_INT(0, atomic_load(&runs));
  ASSERT_TRUE(!s.press_seen);
}

TEST(event_from_other_host_ignored) {
  expect_ignored("127.0.0.2", "brjtest");
}

TEST(event_for_other_name_ignored) {
  expect_ignored("127.0.0.1", "someone");
}

TEST(press_while_locked_is_dropped) {
  fixture_t f;
  ASSERT_TRUE(setup(&f, false, false));
  f.cfg.lock_wait_ms = 300;
  ASSERT_TRUE(start(&f));
  bool registered = wait_state(&f, BRJ_REG_OK, 2000);
  bool locked = brj_devlock_try(BRJ_DEV_PRINT);
  int port = 0, fd = bind_local("127.0.0.1", &port);
  bool sent = locked && fd >= 0 && send_event(fd, f.cfg.event_port, "brjtest");
  int64_t deadline = now_ms() + 1200;
  while (sent && !atomic_load(&f.busy_warn) && now_ms() < deadline)
    pause_ms(10);
  brj_dev_owner_t owner = brj_devlock_owner();
  if (locked)
    brj_devlock_release();
  if (fd >= 0)
    close(fd);
  cleanup(&f);
  ASSERT_TRUE(registered && locked && sent);
  ASSERT_TRUE(atomic_load(&f.busy_warn));
  ASSERT_EQ_INT(0, atomic_load(&runs));
  ASSERT_EQ_INT(BRJ_DEV_PRINT, owner);
}

TEST(port_in_use_keeps_running) {
  fixture_t f;
  ASSERT_TRUE(setup(&f, false, true));
  ASSERT_TRUE(start(&f));
  brj_buttons_state_t s = state(&f);
  pause_ms(100);
  cleanup(&f);
  ASSERT_TRUE(!s.listening);
  ASSERT_TRUE(strstr(s.listen_error, "in use"));
  ASSERT_EQ_INT(0, atomic_load(&f.fake.count));
}

TEST(failed_scan_logs_kept_pages) {
  fixture_t f;
  ASSERT_TRUE(setup(&f, false, false));
  f.cfg.run = run_one_page_then_fail;
  ASSERT_TRUE(start(&f));
  bool registered = wait_state(&f, BRJ_REG_OK, 2000);
  int port = 0, fd = bind_local("127.0.0.1", &port);
  bool sent = fd >= 0 && send_event(fd, f.cfg.event_port, "brjtest");
  int64_t deadline = now_ms() + 3000;
  brj_buttons_state_t s = state(&f);
  while (sent && (s.scanning || s.last_result != BRJ_SCAN_ERR_IO) && now_ms() < deadline) {
    pause_ms(10);
    s = state(&f);
  }
  bool logged = atomic_load(&f.pages_logged);
  if (fd >= 0)
    close(fd);
  empty_folder(f.conf.folder);
  cleanup(&f);
  ASSERT_TRUE(registered && sent);
  ASSERT_EQ_INT(BRJ_SCAN_ERR_IO, s.last_result);
  ASSERT_EQ_INT(1, s.last_pages);
  ASSERT_TRUE(logged);
}

TEST(stop_cancels_running_scan) {
  fixture_t f;
  ASSERT_TRUE(setup(&f, false, false));
  f.cfg.run = run_until_canceled;
  ASSERT_TRUE(start(&f));
  bool registered = wait_state(&f, BRJ_REG_OK, 2000);
  int port = 0, fd = bind_local("127.0.0.1", &port);
  bool sent = fd >= 0 && send_event(fd, f.cfg.event_port, "brjtest");
  int64_t deadline = now_ms() + 2000;
  while (sent && !atomic_load(&scan_entered) && now_ms() < deadline)
    pause_ms(5);
  bool entered = atomic_load(&scan_entered);
  int64_t before = now_ms();
  brj_buttons_stop(f.buttons);
  int64_t elapsed = now_ms() - before;
  f.buttons = NULL;
  if (fd >= 0)
    close(fd);
  cleanup(&f);
  ASSERT_TRUE(registered && sent && entered);
  ASSERT_TRUE(elapsed < 1000);
}

TEST(stop_joins_cleanly) {
  fixture_t f;
  ASSERT_TRUE(setup(&f, true, false));
  ASSERT_TRUE(start(&f));
  // Stop while registration is waiting for a reply.
  bool waiting = wait_requests(&f, 1, 1000);
  int64_t before = now_ms();
  brj_buttons_stop(f.buttons);
  int64_t elapsed = now_ms() - before;
  f.buttons = NULL;
  int fd = bind_local("0.0.0.0", &f.cfg.event_port);
  if (fd >= 0)
    close(fd);
  cleanup(&f);
  ASSERT_TRUE(waiting);
  ASSERT_TRUE(elapsed < 100);
  ASSERT_TRUE(fd >= 0);
}

RUN_TESTS()
