// SPDX-License-Identifier: GPL-3.0-or-later
#define _XOPEN_SOURCE 700
#include "escl.h"

#include "devlock.h"
#include "scan_out.h"

#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <limits.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

enum { CLIENT_POLL_MS = 250 };

typedef struct page_s {
  struct page_s *next;
  int64_t ready_ms;
} page_t;

typedef struct {
  char uuid[37];
  char dir[PATH_MAX];
  brj_escl_settings_t settings;
  pthread_t worker;
  bool running, started, canceled, discarded, posting;
  brj_escl_gone_fn gone;
  void *gone_ctx;
  brj_escl_job_state_t state;
  brj_scan_result_t result;
  char error[256];
  int64_t created_ms, start_deadline, ended_ms;
  unsigned spooled, served;
  page_t *first, *last;
} job_t;

struct brj_escl_s {
  brj_escl_cfg_t cfg;
  char *spool_dir;
  pthread_mutex_t mutex;
  pthread_cond_t changed;
  pthread_t timer;
  bool stopping, probing, offline, busy;
  int64_t cache_until;
  brj_escl_adf_t adf;
  job_t job; // uuid[0] == 0 when the slot is empty
};

static int64_t now_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void wait_until(brj_escl_t *e, int64_t deadline) {
  struct timespec ts = {deadline / 1000, (deadline % 1000) * 1000000L};
  pthread_cond_timedwait(&e->changed, &e->mutex, &ts);
}

static void set_error(char *err, size_t len, const char *message) {
  if (err && len)
    snprintf(err, len, "%s", message);
}

static int remove_tree_entry(const char *path, const struct stat *st, int type,
                             struct FTW *where) {
  (void)st;
  (void)type;
  (void)where;
  return remove(path);
}

static int remove_spool_entry(const char *path, const struct stat *st, int type,
                              struct FTW *where) {
  return where->level ? remove_tree_entry(path, st, type, where) : 0;
}

static bool make_uuid(char uuid[37]) {
  unsigned char bytes[16];
  int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
  if (fd < 0)
    return false;
  size_t used = 0;
  while (used < sizeof bytes) {
    ssize_t n = read(fd, bytes + used, sizeof bytes - used);
    if (n < 0 && errno == EINTR)
      continue;
    if (n <= 0)
      break;
    used += (size_t)n;
  }
  close(fd);
  if (used != sizeof bytes)
    return false;
  bytes[6] = (bytes[6] & 0x0f) | 0x40;
  bytes[8] = (bytes[8] & 0x3f) | 0x80;
  char *out = uuid;
  for (size_t i = 0; i < sizeof bytes; i++) {
    if (i == 4 || i == 6 || i == 8 || i == 10)
      *out++ = '-';
    snprintf(out, 3, "%02x", (unsigned)bytes[i]);
    out += 2;
  }
  return true;
}

static bool page_path(const job_t *j, unsigned number, char *path, size_t len) {
  int n = snprintf(path, len, "%s/%u.%s", j->dir, number,
                   j->settings.format == BRJ_ESCL_PNG ? "png" : "jpg");
  return n >= 0 && (size_t)n < len;
}

// These helpers require the core mutex. A stopped worker has made its last
// access to the core before releasing that mutex.
static void purge_job(brj_escl_t *e) {
  job_t *j = &e->job;
  pthread_join(j->worker, NULL);
  nftw(j->dir, remove_tree_entry, 16, FTW_DEPTH | FTW_PHYS);
  while (j->first) {
    page_t *page = j->first;
    j->first = page->next;
    free(page);
  }
  *j = (job_t){0};
  pthread_cond_broadcast(&e->changed);
}

static void discard_job(brj_escl_t *e) {
  e->job.discarded = e->job.canceled = true;
  if (!e->job.running && !e->job.posting)
    purge_job(e);
  else
    pthread_cond_broadcast(&e->changed);
}

static void cache_feeder(brj_escl_t *e, bool loaded) {
  e->adf = loaded ? BRJ_ESCL_ADF_LOADED : BRJ_ESCL_ADF_EMPTY;
  e->cache_until = now_ms() + e->cfg.adf_cache_ms;
}

static void record_contact(brj_escl_t *e, brj_scan_result_t result, bool started) {
  if (result == BRJ_SCAN_ERR_CANCELED || result == BRJ_SCAN_ERR_INVALID ||
      result == BRJ_SCAN_ERR_SINK)
    return;
  e->cache_until = now_ms() + e->cfg.adf_cache_ms;
  e->busy = result == BRJ_SCAN_ERR_BUSY;
  e->offline = result == BRJ_SCAN_ERR_CONNECT || result == BRJ_SCAN_ERR_TIMEOUT ||
               (started && result == BRJ_SCAN_ERR_IO);
  if (result == BRJ_SCAN_ERR_FEEDER_EMPTY || result == BRJ_SCAN_ERR_FEEDER_LOADED)
    cache_feeder(e, result == BRJ_SCAN_ERR_FEEDER_LOADED);
}

static bool canceled(void *ctx) {
  brj_escl_t *e = ctx;
  pthread_mutex_lock(&e->mutex);
  bool yes = e->job.canceled;
  pthread_mutex_unlock(&e->mutex);
  return yes;
}

static void started(void *ctx, bool from_adf) {
  brj_escl_t *e = ctx;
  pthread_mutex_lock(&e->mutex);
  job_t *j = &e->job;
  record_contact(e, BRJ_SCAN_OK, true);
  cache_feeder(e, from_adf);
  if (now_ms() >= j->start_deadline || (j->gone && j->gone(j->gone_ctx)))
    discard_job(e);
  if (!j->canceled)
    j->started = true;
  pthread_cond_broadcast(&e->changed);
  pthread_mutex_unlock(&e->mutex);
}

static bool spool_page(void *ctx, const brj_scan_page_t *pg) {
  brj_escl_t *e = ctx;
  job_t *j = &e->job;
  char path[PATH_MAX];
  if (canceled(e))
    return false;
  if (!page_path(j, j->spooled + 1, path, sizeof path)) {
    set_error(j->error, sizeof j->error, "Scan spool path is too long");
    return false;
  }

  page_t *page = malloc(sizeof *page);
  if (!page) {
    set_error(j->error, sizeof j->error, "Unable to allocate scan page");
    return false;
  }
  brj_out_format_t format = j->settings.format == BRJ_ESCL_PNG ? BRJ_OUT_PNG : BRJ_OUT_JPEG;
  if (!brj_scan_page_write(pg, format, path, j->error, sizeof j->error)) {
    free(page);
    return false;
  }

  pthread_mutex_lock(&e->mutex);
  *page = (page_t){.ready_ms = now_ms()};
  if (j->last)
    j->last->next = page;
  else
    j->first = page;
  j->last = page;
  j->spooled++;
  pthread_cond_broadcast(&e->changed);
  pthread_mutex_unlock(&e->mutex);
  return true;
}

static void *scan_worker(void *ctx) {
  brj_escl_t *e = ctx;
  job_t *j = &e->job;
  brj_scan_opts_t opts;
  brj_scan_opts_default(&opts);
  opts.port = e->cfg.scan_port;
  opts.canceled = canceled;
  opts.cancel_ctx = e;
  opts.on_started = started;
  opts.started_ctx = e;

  char host[256], error[sizeof j->error] = "";
  brj_scan_result_t result = BRJ_SCAN_ERR_CONNECT;
  if (e->cfg.get_host(e->cfg.host_ctx, host, sizeof host))
    result = e->cfg.run(e->cfg.model, host, &opts, &j->settings.rq,
                        spool_page, e, error, sizeof error);
  else
    set_error(error, sizeof error, "Scanner device address is unavailable");

  if (!*j->error && result != BRJ_SCAN_OK)
    set_error(j->error, sizeof j->error, *error ? error : brj_scan_result_str(result));
  if (e->cfg.log && result != BRJ_SCAN_OK && result != BRJ_SCAN_ERR_CANCELED) {
    const char *message = result == BRJ_SCAN_ERR_FEEDER_LOADED
      ? "paper is in the document feeder; remove it to scan from the glass" : j->error;
    e->cfg.log(e->cfg.log_ctx, 2, message);
  }

  pthread_mutex_lock(&e->mutex);
  record_contact(e, result, j->started);
  j->result = result;
  j->ended_ms = now_ms();
  if (j->canceled || result == BRJ_SCAN_ERR_CANCELED)
    j->state = BRJ_ESCL_JOB_CANCELED;
  else if (result == BRJ_SCAN_OK)
    j->state = BRJ_ESCL_JOB_COMPLETED;
  else
    j->state = BRJ_ESCL_JOB_ABORTED;
  brj_devlock_release();
  j->running = false;
  pthread_cond_broadcast(&e->changed);
  pthread_mutex_unlock(&e->mutex);
  return NULL;
}

static void *timer_worker(void *ctx) {
  brj_escl_t *e = ctx;
  pthread_mutex_lock(&e->mutex);
  while (!e->stopping) {
    job_t *j = &e->job;
    int64_t now = now_ms();
    int64_t wake = now + e->cfg.tick_ms;
    if (j->running && !j->canceled && j->first) {
      int64_t expiry = j->first->ready_ms + e->cfg.unserved_timeout_ms;
      if (now >= expiry) {
        j->canceled = true;
        pthread_cond_broadcast(&e->changed);
      } else if (expiry < wake) {
        wake = expiry;
      }
    }
    if (j->uuid[0] && !j->running && !j->posting) {
      int64_t expiry = j->ended_ms + e->cfg.finished_ttl_ms;
      if (j->discarded || now >= expiry)
        purge_job(e);
      else if (expiry < wake)
        wake = expiry;
    }
    wait_until(e, wake);
  }
  pthread_mutex_unlock(&e->mutex);
  return NULL;
}

void brj_escl_cfg_default(brj_escl_cfg_t *c) {
  *c = (brj_escl_cfg_t){
    .model = brj_model_j470dw(),
    .scan_port = BRJ_SCAN_PORT,
    .run = brj_scan_run,
    .probe = brj_scan_probe,
    .start_timeout_ms = 25000,
    .unserved_timeout_ms = 120000,
    .finished_ttl_ms = 300000,
    .adf_cache_ms = 5000,
    .probe_wait_ms = 8000,
    .tick_ms = 10000
  };
}

brj_escl_t *brj_escl_new(const brj_escl_cfg_t *c) {
  if (!c || !c->model || !c->spool_dir || !*c->spool_dir || !c->get_host ||
      !c->run || !c->probe || c->tick_ms <= 0)
    return NULL;

  brj_escl_t *e = calloc(1, sizeof *e);
  if (!e)
    return NULL;
  e->cfg = *c;
  e->spool_dir = strdup(c->spool_dir);
  if (!e->spool_dir)
    goto fail;
  size_t len = strlen(e->spool_dir);
  while (len > 1 && e->spool_dir[len - 1] == '/')
    e->spool_dir[--len] = '\0';
  if (len + sizeof "/00000000-0000-0000-0000-000000000000/4294967295.png.part" > PATH_MAX)
    goto fail;

  struct stat st;
  if ((mkdir(e->spool_dir, 0700) && errno != EEXIST) ||
      lstat(e->spool_dir, &st) || !S_ISDIR(st.st_mode) ||
      nftw(e->spool_dir, remove_spool_entry, 16, FTW_DEPTH | FTW_PHYS))
    goto fail;

  if (pthread_mutex_init(&e->mutex, NULL))
    goto fail;
  pthread_condattr_t attr;
  if (pthread_condattr_init(&attr))
    goto fail_mutex;
  int rc = pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
  if (!rc)
    rc = pthread_cond_init(&e->changed, &attr);
  pthread_condattr_destroy(&attr);
  if (rc)
    goto fail_mutex;
  if (pthread_create(&e->timer, NULL, timer_worker, e)) {
    pthread_cond_destroy(&e->changed);
    goto fail_mutex;
  }
  return e;

fail_mutex:
  pthread_mutex_destroy(&e->mutex);
fail:
  free(e->spool_dir);
  free(e);
  return NULL;
}

void brj_escl_free(brj_escl_t *e) {
  if (!e)
    return;
  pthread_mutex_lock(&e->mutex);
  e->stopping = true;
  e->job.canceled = true;
  pthread_cond_broadcast(&e->changed);
  while (e->job.running)
    pthread_cond_wait(&e->changed, &e->mutex);
  if (e->job.uuid[0])
    purge_job(e);
  pthread_mutex_unlock(&e->mutex);

  pthread_join(e->timer, NULL);
  nftw(e->spool_dir, remove_spool_entry, 16, FTW_DEPTH | FTW_PHYS);
  pthread_cond_destroy(&e->changed);
  pthread_mutex_destroy(&e->mutex);
  free(e->spool_dir);
  free(e);
}

static int start_error(brj_scan_result_t result) {
  switch (result) {
  case BRJ_SCAN_ERR_INVALID:
  case BRJ_SCAN_ERR_FEEDER_EMPTY:
  case BRJ_SCAN_ERR_FEEDER_LOADED:
    return 409;
  case BRJ_SCAN_ERR_BUSY:
  case BRJ_SCAN_ERR_CONNECT:
  case BRJ_SCAN_ERR_TIMEOUT:
  case BRJ_SCAN_ERR_CANCELED:
    return 503;
  default:
    return 500;
  }
}

static int wait_for_start(brj_escl_t *e, char uuid[37], char *err, size_t errlen) {
  job_t *j = &e->job;
  int status;
  for (;;) {
    int64_t now = now_ms();
    if (j->discarded || (j->gone && j->gone(j->gone_ctx))) {
      set_error(err, errlen, "Scan start canceled");
      status = 503;
      break;
    }
    if (j->started) {
      memcpy(uuid, j->uuid, sizeof j->uuid);
      status = 201;
      break;
    }
    if (!j->running && j->ended_ms < j->start_deadline) {
      set_error(err, errlen, *j->error ? j->error : "Scan ended before starting");
      status = start_error(j->result);
      break;
    }
    if (now >= j->start_deadline) {
      set_error(err, errlen, "Timed out waiting for the scanner to start");
      status = 503;
      break;
    }
    int64_t deadline = j->start_deadline;
    if (j->gone && deadline > now + CLIENT_POLL_MS)
      deadline = now + CLIENT_POLL_MS;
    wait_until(e, deadline);
  }
  j->gone = NULL;
  j->gone_ctx = NULL;
  j->posting = false;
  if (status != 201)
    discard_job(e);
  else
    pthread_cond_broadcast(&e->changed); // The timer may now expire a finished job.
  return status;
}

int brj_escl_start_job(brj_escl_t *e, const char *xml, size_t len,
                       brj_escl_gone_fn gone, void *gone_ctx,
                       char uuid[37], char *err, size_t errlen) {
  uuid[0] = '\0';
  brj_escl_settings_t settings;
  int status = brj_escl_parse_settings(e->cfg.model, xml, len, &settings, err, errlen);
  if (status)
    return status;

  pthread_mutex_lock(&e->mutex);
  job_t *j = &e->job;
  if (j->running || j->posting || !brj_devlock_try(BRJ_DEV_SCAN)) {
    pthread_mutex_unlock(&e->mutex);
    set_error(err, errlen, "Scanner device is busy");
    return 503;
  }
  if (j->uuid[0])
    purge_job(e);
  if (!make_uuid(j->uuid))
    goto fail;
  snprintf(j->dir, sizeof j->dir, "%s/%s", e->spool_dir, j->uuid);
  if (mkdir(j->dir, 0700))
    goto fail;
  j->settings = settings;
  j->created_ms = now_ms();
  j->start_deadline = j->created_ms + e->cfg.start_timeout_ms;
  j->state = BRJ_ESCL_JOB_PROCESSING;
  j->running = j->posting = true;
  j->gone = gone;
  j->gone_ctx = gone_ctx;
  if (pthread_create(&j->worker, NULL, scan_worker, e)) {
    rmdir(j->dir);
    goto fail;
  }

  status = wait_for_start(e, uuid, err, errlen);
  pthread_mutex_unlock(&e->mutex);
  return status;

fail:
  *j = (job_t){0};
  brj_devlock_release();
  pthread_mutex_unlock(&e->mutex);
  set_error(err, errlen, "Unable to create the scan job");
  return 500;
}

static bool job_matches(const job_t *j, const char *uuid) {
  return j->uuid[0] && !j->discarded && strcmp(j->uuid, uuid) == 0;
}

int brj_escl_next_document(brj_escl_t *e, const char *uuid, brj_escl_gone_fn gone,
                           void *gone_ctx, char *path, size_t pathlen, const char **mime) {
  pthread_mutex_lock(&e->mutex);
  job_t *j = &e->job;
  int status = 404;
  while (job_matches(j, uuid) && !(gone && gone(gone_ctx))) {
    if (j->first) {
      if (page_path(j, j->served + 1, path, pathlen)) {
        *mime = brj_escl_format_mime(j->settings.format);
        status = 200;
      } else {
        status = 500;
      }
      break;
    }
    if (!j->running) {
      if (j->state == BRJ_ESCL_JOB_ABORTED)
        status = 500;
      break;
    }
    if (gone)
      wait_until(e, now_ms() + CLIENT_POLL_MS);
    else
      pthread_cond_wait(&e->changed, &e->mutex);
  }
  pthread_mutex_unlock(&e->mutex);
  return status;
}

void brj_escl_document_sent(brj_escl_t *e, const char *uuid, const char *path) {
  pthread_mutex_lock(&e->mutex);
  job_t *j = &e->job;
  char expected[PATH_MAX];
  if (job_matches(j, uuid) && j->first &&
      page_path(j, j->served + 1, expected, sizeof expected) && strcmp(expected, path) == 0) {
    unlink(expected);
    page_t *page = j->first;
    j->first = page->next;
    if (!j->first)
      j->last = NULL;
    free(page);
    j->served++;
  }
  pthread_mutex_unlock(&e->mutex);
}

int brj_escl_delete_job(brj_escl_t *e, const char *uuid) {
  pthread_mutex_lock(&e->mutex);
  bool found = job_matches(&e->job, uuid);
  if (found)
    discard_job(e);
  pthread_mutex_unlock(&e->mutex);
  return found ? 200 : 404;
}

// Enter and leave with the core mutex held. The device lock covers the probe
// while the core mutex is released, so status readers can wait independently.
static void refresh_cache(brj_escl_t *e) {
  if (e->probing) {
    int64_t deadline = now_ms() + e->cfg.probe_wait_ms;
    while (e->probing && now_ms() < deadline)
      wait_until(e, deadline);
    return;
  }
  if (e->job.running || now_ms() < e->cache_until || !brj_devlock_try(BRJ_DEV_PROBE))
    return;

  e->probing = true;
  pthread_mutex_unlock(&e->mutex);
  brj_scan_opts_t opts;
  brj_scan_opts_default(&opts);
  opts.port = e->cfg.scan_port;
  char host[256], err[256];
  bool loaded = false;
  brj_scan_result_t result = BRJ_SCAN_ERR_CONNECT;
  if (e->cfg.get_host(e->cfg.host_ctx, host, sizeof host))
    result = e->cfg.probe(e->cfg.model, host, &opts, &loaded, err, sizeof err);

  pthread_mutex_lock(&e->mutex);
  record_contact(e, result, false);
  if (result == BRJ_SCAN_OK)
    cache_feeder(e, loaded);
  e->probing = false;
  brj_devlock_release();
  pthread_cond_broadcast(&e->changed);
}

char *brj_escl_status(brj_escl_t *e) {
  pthread_mutex_lock(&e->mutex);
  refresh_cache(e);
  brj_escl_status_t status = {.state = BRJ_ESCL_IDLE, .adf = e->adf};
  brj_dev_owner_t owner = brj_devlock_owner();
  if (e->job.running || owner == BRJ_DEV_PRINT || owner == BRJ_DEV_SCAN || e->busy)
    status.state = BRJ_ESCL_PROCESSING;
  else if (e->offline)
    status.state = BRJ_ESCL_DOWN;

  brj_escl_job_info_t info;
  job_t *j = &e->job;
  if (j->uuid[0] && !j->discarded) {
    info = (brj_escl_job_info_t){
      .state = j->state,
      .age_s = (unsigned)((now_ms() - j->created_ms) / 1000),
      .images_completed = j->spooled,
      .images_to_transfer = j->spooled - j->served
    };
    memcpy(info.uuid, j->uuid, sizeof info.uuid);
    status.job = &info;
  }
  pthread_mutex_unlock(&e->mutex);
  return brj_escl_status_xml(&status);
}
