// SPDX-License-Identifier: GPL-3.0-or-later
#define _POSIX_C_SOURCE 200809L
#include "devlock.h"
#include "escl.h"
#include "held_resolver.h"
#include "test.h"

#include <dirent.h>
#include <limits.h>
#include <png.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

static const char glass[] =
  "<ScanSettings><ColorMode>Grayscale8</ColorMode></ScanSettings>";
static const char feeder[] =
  "<ScanSettings><InputSource>Feeder</InputSource><ColorMode>Grayscale8</ColorMode></ScanSettings>";

static struct {
  bool starts, hold, loaded, skip_page_number;
  unsigned pages;
  int page_delay_ms, probe_delay_ms;
  brj_scan_result_t result, probe_result;
  atomic_bool saw_cancel;
  atomic_uint probes, written;
} script;

static int64_t now_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void pause_ms(int ms) {
  struct timespec ts = {ms / 1000, (ms % 1000) * 1000000L};
  nanosleep(&ts, NULL);
}

static bool wait_or_cancel(const brj_scan_opts_t *opts, int ms) {
  int64_t deadline = now_ms() + ms;
  do {
    if (opts->canceled(opts->cancel_ctx)) {
      atomic_store(&script.saw_cancel, true);
      return false;
    }
    pause_ms(5);
  } while (now_ms() < deadline);
  return true;
}

static brj_scan_result_t run(const brj_model_t *model, const char *host,
                            const brj_scan_opts_t *opts, const brj_scan_request_t *rq,
                            brj_scan_page_fn sink, void *ctx, char *err, size_t errlen) {
  (void)model;
  (void)host;
  (void)err;
  (void)errlen;
  if (!script.starts) {
    if (script.hold && !wait_or_cancel(opts, 5000))
      return BRJ_SCAN_ERR_CANCELED;
    return script.result;
  }
  bool adf = rq->source == BRJ_SCAN_SRC_ADF;
  opts->on_started(opts->started_ctx, adf);
  for (unsigned i = 1; i <= script.pages; i++) {
    if (!wait_or_cancel(opts, script.page_delay_ms))
      return BRJ_SCAN_ERR_CANCELED;
    const brj_scan_px_area_t area = {0, 0, 4, 2};
    const uint8_t row[] = {i, 80, 160, 240};
    unsigned number = script.skip_page_number ? i + 1 : i;
    brj_scan_chunk_t chunk = {BRJ_CHUNK_RAW_ROW, 0x40, number, 0, row, sizeof row, 12 + sizeof row};
    brj_scan_page_t *pg = brj_scan_page_new(number, BRJ_SCAN_GRAY, 300, &area, adf);
    if (!pg || !brj_scan_page_add(pg, &chunk) || !brj_scan_page_add(pg, &chunk) ||
        !brj_scan_page_finish(pg)) {
      brj_scan_page_free(pg);
      return BRJ_SCAN_ERR_SINK;
    }
    bool ok = sink(ctx, pg);
    brj_scan_page_free(pg);
    if (!ok)
      return BRJ_SCAN_ERR_SINK;
    atomic_fetch_add(&script.written, 1);
  }
  if (script.hold && !wait_or_cancel(opts, 5000))
    return BRJ_SCAN_ERR_CANCELED;
  return script.result;
}

static brj_scan_result_t probe(const brj_model_t *model, const char *host,
                              const brj_scan_opts_t *opts, bool *loaded, char *err, size_t errlen) {
  (void)model;
  (void)host;
  (void)opts;
  (void)err;
  (void)errlen;
  atomic_fetch_add(&script.probes, 1);
  pause_ms(script.probe_delay_ms);
  *loaded = script.loaded;
  return script.probe_result;
}

static bool get_host(void *ctx, char *buf, size_t len) {
  (void)ctx;
  snprintf(buf, len, "127.0.0.1");
  return true;
}

typedef struct {
  brj_escl_t *core;
  char spool[sizeof "/tmp/brj-escl-test-XXXXXX"];
} fixture_t;

static void cleanup(fixture_t *f) {
  if (f->core)
    brj_escl_free(f->core);
  rmdir(f->spool);
}

static void setup(fixture_t *f, int tick_ms) {
  script.starts = true;
  script.hold = script.loaded = script.skip_page_number = false;
  script.pages = 1;
  script.page_delay_ms = script.probe_delay_ms = 0;
  script.result = script.probe_result = BRJ_SCAN_OK;
  atomic_store(&script.saw_cancel, false);
  atomic_store(&script.probes, 0);
  atomic_store(&script.written, 0);
  if (!mkdtemp(f->spool))
    return;
  brj_escl_cfg_t cfg;
  brj_escl_cfg_default(&cfg);
  cfg.model = brj_model_j470dw();
  cfg.spool_dir = f->spool;
  cfg.get_host = get_host;
  cfg.run = run;
  cfg.probe = probe;
  cfg.start_timeout_ms = 500;
  cfg.unserved_timeout_ms = cfg.finished_ttl_ms = cfg.probe_wait_ms = 300;
  cfg.adf_cache_ms = 200;
  cfg.tick_ms = tick_ms;
  f->core = brj_escl_new(&cfg);
}

#define FIXTURE_WITH_TICK(tick_ms) \
  fixture_t f __attribute__((cleanup(cleanup))) = {.spool = "/tmp/brj-escl-test-XXXXXX"}; \
  setup(&f, tick_ms); \
  ASSERT_TRUE(f.core); \
  char uuid[37] = ""

#define FIXTURE() FIXTURE_WITH_TICK(50)

static int start(fixture_t *f, const char *xml, char uuid[37]) {
  char err[160] = "";
  int status = brj_escl_start_job(f->core, xml, strlen(xml), NULL, NULL, uuid, err, sizeof err);
  if (status != 201 && !*err)
    return -1;
  return status;
}

static int next(fixture_t *f, const char *uuid) {
  char path[PATH_MAX];
  const char *mime;
  int status = brj_escl_next_document(f->core, uuid, NULL, NULL, path, sizeof path, &mime);
  if (status == 200)
    brj_escl_document_sent(f->core, uuid, path);
  return status;
}

static bool status_has(fixture_t *f, const char *text) {
  char *xml = brj_escl_status(f->core);
  bool found = xml && strstr(xml, text);
  free(xml);
  return found;
}

static bool empty(const char *path) {
  DIR *d = opendir(path);
  if (!d)
    return false;
  bool clear = true;
  for (struct dirent *entry; (entry = readdir(d));) {
    if (strcmp(entry->d_name, ".") && strcmp(entry->d_name, "..")) {
      clear = false;
      break;
    }
  }
  closedir(d);
  return clear;
}

static bool await_cleanup(fixture_t *f, int ms) {
  int64_t deadline = now_ms() + ms;
  while (!empty(f->spool) && now_ms() < deadline)
    pause_ms(5);
  return empty(f->spool);
}

static bool await_cancel(int ms) {
  int64_t deadline = now_ms() + ms;
  while (!atomic_load(&script.saw_cancel) && now_ms() < deadline)
    pause_ms(5);
  return atomic_load(&script.saw_cancel);
}

TEST(start_job_201_then_pages_then_404) {
  FIXTURE();
  ASSERT_EQ_INT(start(&f, glass, uuid), 201);
  ASSERT_EQ_INT(strlen(uuid), 36);
  ASSERT_EQ_INT(uuid[14], '4');
  ASSERT_TRUE(strchr("89ab", uuid[19]));
  char path[PATH_MAX];
  const char *mime;
  ASSERT_EQ_INT(brj_escl_next_document(f.core, uuid, NULL, NULL, path, sizeof path, &mime), 200);
  ASSERT_EQ_STR(mime, "image/png");
  png_image image = {.version = PNG_IMAGE_VERSION};
  bool valid = png_image_begin_read_from_file(&image, path);
  unsigned width = image.width, height = image.height;
  png_image_free(&image);
  ASSERT_TRUE(valid);
  ASSERT_EQ_INT(width, 4);
  ASSERT_EQ_INT(height, 2);
  brj_escl_document_sent(f.core, uuid, path);
  ASSERT_EQ_INT(access(path, F_OK), -1);
  ASSERT_EQ_INT(next(&f, uuid), 404);
  ASSERT_EQ_INT(brj_escl_delete_job(f.core, uuid), 200);
  ASSERT_TRUE(empty(f.spool));
}

TEST(adf_three_pages) {
  FIXTURE();
  script.pages = 3;
  ASSERT_EQ_INT(start(&f, feeder, uuid), 201);
  for (unsigned i = 1; i <= 3; i++) {
    char path[PATH_MAX], expected[PATH_MAX];
    const char *mime;
    snprintf(expected, sizeof expected, "%s/%s/%u.png", f.spool, uuid, i);
    ASSERT_EQ_INT(brj_escl_next_document(f.core, uuid, NULL, NULL, path, sizeof path, &mime), 200);
    ASSERT_EQ_STR(path, expected);
    brj_escl_document_sent(f.core, uuid, path);
    brj_escl_document_sent(f.core, uuid, path);
  }
  ASSERT_EQ_INT(next(&f, uuid), 404);
}

TEST(adf_spool_uses_delivery_order) {
  FIXTURE();
  script.skip_page_number = true;
  ASSERT_EQ_INT(start(&f, feeder, uuid), 201);
  char path[PATH_MAX];
  const char *mime;
  ASSERT_EQ_INT(brj_escl_next_document(f.core, uuid, NULL, NULL, path, sizeof path, &mime), 200);
  ASSERT_EQ_INT(access(path, F_OK), 0);
  brj_escl_document_sent(f.core, uuid, path);
  ASSERT_EQ_INT(next(&f, uuid), 404);
}

TEST(start_job_maps_errors) {
  FIXTURE();
  const struct {
    brj_scan_result_t result;
    int status;
    const char *xml;
  } cases[] = {
    {BRJ_SCAN_ERR_BUSY, 503, "<pwg:State>Processing"},
    {BRJ_SCAN_ERR_FEEDER_EMPTY, 409, "ScannerAdfEmpty"},
    {BRJ_SCAN_ERR_FEEDER_LOADED, 409, "ScannerAdfLoaded"},
    {BRJ_SCAN_ERR_CONNECT, 503, "<pwg:State>Down"},
    {BRJ_SCAN_ERR_TIMEOUT, 503, "<pwg:State>Down"},
    {BRJ_SCAN_ERR_PROTOCOL, 500, "<pwg:State>Idle"},
    {BRJ_SCAN_ERR_INVALID, 409, "<pwg:State>Idle"},
  };
  for (size_t i = 0; i < sizeof cases / sizeof *cases; i++) {
    script.starts = false;
    script.result = cases[i].result;
    ASSERT_EQ_INT(start(&f, glass, uuid), cases[i].status);
    ASSERT_TRUE(status_has(&f, cases[i].xml));
    ASSERT_TRUE(empty(f.spool));
    script.starts = true;
    script.result = BRJ_SCAN_OK;
    ASSERT_EQ_INT(start(&f, glass, uuid), 201);
    ASSERT_EQ_INT(next(&f, uuid), 200);
    ASSERT_EQ_INT(next(&f, uuid), 404);
  }
}

TEST(prestart_protocol_error_updates_down_status) {
  FIXTURE();
  script.starts = false;
  script.result = BRJ_SCAN_ERR_CONNECT;
  ASSERT_EQ_INT(start(&f, glass, uuid), 503);
  ASSERT_TRUE(status_has(&f, "<pwg:State>Down"));
  script.result = BRJ_SCAN_ERR_PROTOCOL;
  ASSERT_EQ_INT(start(&f, glass, uuid), 500);
  ASSERT_TRUE(status_has(&f, "<pwg:State>Idle"));
}

TEST(start_timeout_503_and_cancels) {
  FIXTURE();
  script.starts = false;
  script.hold = true;
  int64_t began = now_ms();
  ASSERT_EQ_INT(start(&f, glass, uuid), 503);
  ASSERT_TRUE(now_ms() - began >= 450 && now_ms() - began < 800);
  ASSERT_TRUE(await_cancel(300));
  ASSERT_TRUE(await_cleanup(&f, 300));
}

TEST(second_post_while_running_503) {
  FIXTURE();
  script.hold = true;
  char other[37];
  ASSERT_EQ_INT(start(&f, glass, uuid), 201);
  ASSERT_EQ_INT(start(&f, glass, other), 503);
}

TEST(post_while_print_holds_lock_503) {
  FIXTURE();
  ASSERT_TRUE(brj_devlock_try(BRJ_DEV_PRINT));
  int status = start(&f, glass, uuid);
  bool processing = status_has(&f, "<pwg:State>Processing");
  brj_devlock_release();
  ASSERT_EQ_INT(status, 503);
  ASSERT_TRUE(processing);
  ASSERT_EQ_INT(atomic_load(&script.probes), 0);
}

TEST(aborted_after_pages_gives_500) {
  FIXTURE();
  script.result = BRJ_SCAN_ERR_IO;
  ASSERT_EQ_INT(start(&f, glass, uuid), 201);
  ASSERT_EQ_INT(next(&f, uuid), 200);
  ASSERT_EQ_INT(next(&f, uuid), 500);
  ASSERT_TRUE(status_has(&f, "<pwg:State>Down"));
}

TEST(next_document_waits_for_page) {
  FIXTURE();
  script.page_delay_ms = 200;
  int64_t began = now_ms();
  ASSERT_EQ_INT(start(&f, glass, uuid), 201);
  ASSERT_EQ_INT(next(&f, uuid), 200);
  ASSERT_TRUE(now_ms() - began >= 150);
}

static bool gone(void *ctx) {
  return now_ms() >= *(int64_t *)ctx;
}

TEST(next_document_stops_when_client_gone) {
  FIXTURE();
  script.page_delay_ms = 1000;
  ASSERT_EQ_INT(start(&f, glass, uuid), 201);
  int64_t began = now_ms(), deadline = began + 100;
  char path[PATH_MAX];
  const char *mime;
  ASSERT_TRUE(brj_escl_next_document(f.core, uuid, gone, &deadline, path, sizeof path, &mime) != 200);
  ASSERT_TRUE(now_ms() - began < 400);
}

TEST(start_stops_when_client_gone) {
  FIXTURE();
  script.starts = false;
  script.hold = true;
  int64_t began = now_ms(), deadline = began + 100;
  char err[160];
  ASSERT_EQ_INT(brj_escl_start_job(f.core, glass, strlen(glass), gone, &deadline,
                                  uuid, err, sizeof err), 503);
  ASSERT_TRUE(now_ms() - began < 400);
  ASSERT_TRUE(await_cancel(300));
  ASSERT_TRUE(await_cleanup(&f, 300));
}

TEST(delete_mid_job_cancels) {
  FIXTURE();
  script.pages = 3;
  script.page_delay_ms = 100;
  script.hold = true;
  ASSERT_EQ_INT(start(&f, feeder, uuid), 201);
  int64_t began = now_ms();
  ASSERT_EQ_INT(brj_escl_delete_job(f.core, uuid), 200);
  ASSERT_TRUE(now_ms() - began < 100);
  ASSERT_TRUE(await_cancel(500));
  ASSERT_TRUE(await_cleanup(&f, 500));
  ASSERT_EQ_INT(next(&f, uuid), 404);
}

TEST(unserved_pages_cancel_job) {
  FIXTURE();
  script.pages = 3;
  script.hold = true;
  ASSERT_EQ_INT(start(&f, feeder, uuid), 201);
  ASSERT_TRUE(await_cancel(450));
  ASSERT_EQ_INT(atomic_load(&script.written), 3);
  ASSERT_TRUE(await_cleanup(&f, 750));
  ASSERT_EQ_INT(next(&f, uuid), 404);
}

TEST(finished_job_purged_after_ttl) {
  FIXTURE_WITH_TICK(1000);
  ASSERT_EQ_INT(start(&f, glass, uuid), 201);
  ASSERT_EQ_INT(next(&f, uuid), 200);
  ASSERT_EQ_INT(next(&f, uuid), 404);
  ASSERT_TRUE(await_cleanup(&f, 600));
  ASSERT_EQ_INT(brj_escl_delete_job(f.core, uuid), 404);
}

TEST(status_during_job_does_not_probe) {
  FIXTURE();
  script.hold = true;
  ASSERT_EQ_INT(start(&f, feeder, uuid), 201);
  pause_ms(225);
  ASSERT_TRUE(status_has(&f, "<pwg:State>Processing"));
  ASSERT_TRUE(status_has(&f, "ScannerAdfLoaded"));
  ASSERT_EQ_INT(atomic_load(&script.probes), 0);
}

TEST(status_probe_cached) {
  FIXTURE();
  (void)uuid;
  ASSERT_TRUE(status_has(&f, "ScannerAdfEmpty"));
  pause_ms(50);
  ASSERT_TRUE(status_has(&f, "ScannerAdfEmpty"));
  ASSERT_EQ_INT(atomic_load(&script.probes), 1);
  pause_ms(175);
  ASSERT_TRUE(status_has(&f, "ScannerAdfEmpty"));
  ASSERT_EQ_INT(atomic_load(&script.probes), 2);
}

static void *read_status(void *ctx) {
  return brj_escl_status(ctx);
}

TEST(concurrent_status_shares_probe) {
  FIXTURE();
  (void)uuid;
  script.loaded = true;
  script.probe_delay_ms = 150;
  pthread_t reader;
  ASSERT_EQ_INT(pthread_create(&reader, NULL, read_status, f.core), 0);
  bool loaded = status_has(&f, "ScannerAdfLoaded");
  void *reply = NULL;
  int joined = pthread_join(reader, &reply);
  bool reader_loaded = reply && strstr(reply, "ScannerAdfLoaded");
  free(reply);
  ASSERT_EQ_INT(joined, 0);
  ASSERT_TRUE(loaded && reader_loaded);
  ASSERT_EQ_INT(atomic_load(&script.probes), 1);
}

TEST(status_probe_busy_and_down) {
  FIXTURE();
  (void)uuid;
  script.probe_result = BRJ_SCAN_ERR_BUSY;
  ASSERT_TRUE(status_has(&f, "<pwg:State>Processing"));
  pause_ms(225);
  script.probe_result = BRJ_SCAN_ERR_CONNECT;
  ASSERT_TRUE(status_has(&f, "<pwg:State>Down"));
  pause_ms(225);
  script.probe_result = BRJ_SCAN_OK;
  script.loaded = true;
  ASSERT_TRUE(status_has(&f, "<pwg:State>Idle"));
  ASSERT_TRUE(status_has(&f, "ScannerAdfLoaded"));
}

TEST(new_sweeps_stale_spool) {
  FIXTURE();
  (void)uuid;
  brj_escl_free(f.core);
  f.core = NULL;
  char stale[PATH_MAX];
  snprintf(stale, sizeof stale, "%s/stale.png.part", f.spool);
  FILE *fp = fopen(stale, "w");
  ASSERT_TRUE(fp);
  fclose(fp);
  brj_escl_cfg_t cfg;
  brj_escl_cfg_default(&cfg);
  cfg.model = brj_model_j470dw();
  cfg.get_host = get_host;
  cfg.spool_dir = f.spool;
  f.core = brj_escl_new(&cfg);
  ASSERT_TRUE(f.core);
  ASSERT_TRUE(empty(f.spool));
}

int __wrap_getaddrinfo(const char *node, const char *service,
                       const struct addrinfo *hints, struct addrinfo **result) {
  return held_getaddrinfo(node, service, hints, result, false);
}

static bool held_host(void *ctx, char *host, size_t size) {
  (void)ctx;
  return snprintf(host, size, "%s", HELD_HOST) < (int)size;
}

static bool gone_during_resolution(void *ctx) {
  (void)ctx;
  pthread_mutex_lock(&resolver_lock);
  bool entered = resolver_entered > 0;
  pthread_mutex_unlock(&resolver_lock);
  return entered;
}

typedef struct {
  brj_escl_t *core;
  atomic_bool done;
} shutdown_t;

static void *shutdown_core(void *arg) {
  shutdown_t *s = arg;
  brj_escl_free(s->core);
  atomic_store(&s->done, true);
  return NULL;
}

static void escl_abandon_resolution(bool shutdown) {
  fixture_t f __attribute__((cleanup(cleanup))) = {.spool = "/tmp/brj-escl-test-XXXXXX"};
  ASSERT_TRUE(mkdtemp(f.spool));
  brj_escl_cfg_t cfg;
  brj_escl_cfg_default(&cfg);
  cfg.spool_dir = f.spool;
  cfg.get_host = held_host;
  cfg.start_timeout_ms = 1000;
  f.core = brj_escl_new(&cfg);
  ASSERT_TRUE(f.core);

  hold_resolver();
  char uuid[37], error[160];
  int status = brj_escl_start_job(f.core, glass, strlen(glass), gone_during_resolution,
                                  NULL, uuid, error, sizeof error);
  shutdown_t s = {.core = f.core};
  pthread_t thread;
  if (shutdown && pthread_create(&thread, NULL, shutdown_core, &s) != 0)
    abort();

  bool stopped_while_held = shutdown && wait_for_flag(&s.done, 800);
  int64_t until = now_ms() + 800;
  bool acquired;
  do {
    acquired = brj_devlock_try(BRJ_DEV_PRINT);
    if (!acquired)
      pause_ms(5);
  } while (!acquired && now_ms() < until);
  if (acquired)
    brj_devlock_release();

  release_resolver();
  if (shutdown) {
    pthread_join(thread, NULL);
    f.core = NULL;
  }
  ASSERT_EQ_INT(status, 503);
  ASSERT_TRUE(strstr(error, "Scan start canceled"));
  ASSERT_TRUE(acquired);
  if (shutdown)
    ASSERT_TRUE(stopped_while_held);
}

TEST(start_abandonment_releases_device_while_resolving) { escl_abandon_resolution(false); }
TEST(shutdown_completes_while_resolving) { escl_abandon_resolution(true); }

TEST(default_job_timeouts) {
  brj_escl_cfg_t cfg;
  brj_escl_cfg_default(&cfg);
  ASSERT_EQ_INT(cfg.unserved_timeout_ms, 120000);
  ASSERT_EQ_INT(cfg.finished_ttl_ms, 300000);
}

RUN_TESTS()
