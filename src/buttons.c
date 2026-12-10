// SPDX-License-Identifier: GPL-3.0-or-later
#define _GNU_SOURCE
#include "buttons.h"

#include "button_action.h"
#include "devlock.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct brj_buttons_s {
  brj_buttons_cfg_t cfg;
  pthread_mutex_t mutex;
  pthread_cond_t changed;
  brj_buttons_conf_t conf;
  brj_buttons_state_t state;
  unsigned generation;
  bool stopping, peer_known;
  struct in_addr peer;
  int event_fd, wake[2];
  pthread_t registrar, listener, worker;
  bool registrar_started, listener_started, worker_started;
  brj_skey_dedup_t dedup;

  // The listener writes this job before starting the worker and reuses it
  // after joining that worker. The worker's configuration stays fixed.
  brj_buttons_conf_t job_conf;
  brj_skey_func_t job_func;
  int64_t lock_deadline;
  time_t pressed_at;
};

void brj_buttons_cfg_default(brj_buttons_cfg_t *c) {
  *c = (brj_buttons_cfg_t){
    .model = brj_model_j470dw(),
    .snmp_port = 161, .event_port = 54925, .scan_port = BRJ_SCAN_PORT,
    .community = "internal",
    .register_interval_s = 300, .retry_interval_s = 10, .reply_timeout_ms = 3000,
    .dedup_window_ms = 10000, .lock_wait_ms = 10000,
    .run = brj_scan_run
  };
}

static int64_t now_ms(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return t.tv_sec * INT64_C(1000) + t.tv_nsec / 1000000;
}

static void log_message(brj_buttons_t *b, int level, const char *fmt, ...) {
  if (!b->cfg.log)
    return;
  char msg[1280];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(msg, sizeof(msg), fmt, ap);
  va_end(ap);
  b->cfg.log(b->cfg.log_ctx, level, msg);
}

static bool current_round(const brj_buttons_t *b, unsigned generation) {
  return !b->stopping && b->generation == generation;
}

static bool resolve_device(brj_buttons_t *b, struct sockaddr_in *device) {
  char host[1024] = {0};
  if (!b->cfg.get_host || !b->cfg.get_host(b->cfg.host_ctx, host, sizeof(host)))
    return false;
  struct addrinfo hints = {.ai_family = AF_INET, .ai_socktype = SOCK_DGRAM};
  struct addrinfo *res;
  if (getaddrinfo(host, NULL, &hints, &res) != 0)
    return false;
  memcpy(device, res->ai_addr, sizeof(*device));
  device->sin_port = htons(b->cfg.snmp_port);
  freeaddrinfo(res);
  return true;
}

static int open_registration_socket(const struct sockaddr_in *device, char local_ip[16]) {
  int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
  if (fd < 0)
    return -1;
  struct sockaddr_in addr;
  socklen_t len = sizeof(addr);
  if (connect(fd, (const struct sockaddr *)device, sizeof(*device)) ||
      getsockname(fd, (struct sockaddr *)&addr, &len) ||
      !inet_ntop(AF_INET, &addr.sin_addr, local_ip, 16)) {
    close(fd);
    return -1;
  }
  return fd;
}

static bool wait_reply(brj_buttons_t *b, unsigned generation, int fd, int32_t id,
                       int *status, int64_t deadline) {
  struct pollfd fds[] = {{.fd = fd, .events = POLLIN}, {.fd = b->wake[0], .events = POLLIN}};
  while (true) {
    pthread_mutex_lock(&b->mutex);
    bool current = current_round(b, generation);
    pthread_mutex_unlock(&b->mutex);
    int64_t left = deadline - now_ms();
    if (!current || left <= 0)
      return false;
    // A settings change is noticed promptly even if a device never replies.
    int n = poll(fds, 2, left < 50 ? (int)left : 50);
    if ((n < 0 && errno != EINTR) || fds[1].revents)
      return false;
    if (n <= 0)
      continue;

    // Reading clears pending UDP errors so a retry can still be sent on this
    // socket. Keep the attempt's deadline when an unreachable peer reports one.
    uint8_t response[65536];
    ssize_t len = recv(fd, response, sizeof(response), 0);
    int32_t response_id;
    if (len > 0 && brj_skey_parse_response(response, (size_t)len, &response_id, status) &&
        response_id == id)
      return true;
  }
}

static brj_reg_state_t register_device(brj_buttons_t *b, unsigned generation, int fd,
    const char *name, const char *local_ip, int32_t id, int *status) {
  uint8_t packet[1024];
  size_t len = brj_skey_build_registration(packet, sizeof(packet), name, local_ip,
      b->cfg.event_port, id, b->cfg.community, 360);
  if (!len)
    return BRJ_REG_ERROR;
  for (int attempt = 0; attempt < 3; attempt++) {
    int attempt_error = 0;
    pthread_mutex_lock(&b->mutex);
    bool current = current_round(b, generation);
    if (current && send(fd, packet, len, 0) < 0)
      attempt_error = errno;
    pthread_mutex_unlock(&b->mutex);
    if (!current)
      break;
    if (attempt_error && attempt == 0)
      log_message(b, 2, "Unable to send scan-button registration: %s",
                  strerror(attempt_error));
    if (wait_reply(b, generation, fd, id, status, now_ms() + b->cfg.reply_timeout_ms))
      return *status ? BRJ_REG_ERROR : BRJ_REG_OK;
  }
  *status = 0;
  return BRJ_REG_NO_REPLY;
}

static void *registrar_main(void *ctx) {
  brj_buttons_t *b = ctx;
  unsigned generation = 0, failures = 0;
  uint32_t id = (uint32_t)now_ms();
  pthread_mutex_lock(&b->mutex);
  while (!b->stopping) {
    if (!b->conf.enabled) {
      pthread_cond_wait(&b->changed, &b->mutex);
      continue;
    }
    if (generation != b->generation) {
      generation = b->generation;
      failures = 0;
    }
    char name[16], device_ip[16] = {0}, local_ip[16] = {0};
    strcpy(name, b->conf.lcd_name);
    pthread_mutex_unlock(&b->mutex);

    struct sockaddr_in device = {0};
    bool resolved = resolve_device(b, &device);
    if (resolved)
      inet_ntop(AF_INET, &device.sin_addr, device_ip, sizeof(device_ip));
    int fd = resolved ? open_registration_socket(&device, local_ip) : -1;
    pthread_mutex_lock(&b->mutex);
    if (!current_round(b, generation)) {
      if (fd >= 0)
        close(fd);
      continue;
    }
    bool address_changed = strcmp(b->state.device_ip, device_ip) ||
                           strcmp(b->state.local_ip, local_ip);
    strcpy(b->state.device_ip, device_ip);
    strcpy(b->state.local_ip, local_ip);
    b->peer_known = resolved;
    b->peer = device.sin_addr;
    pthread_mutex_unlock(&b->mutex);

    int status = 0;
    brj_reg_state_t reg = resolved ? BRJ_REG_ERROR : BRJ_REG_NO_HOST;
    if (fd >= 0) {
      reg = register_device(b, generation, fd, name, local_ip,
                            (int32_t)(++id & INT32_MAX), &status);
      close(fd);
    }

    pthread_mutex_lock(&b->mutex);
    if (!current_round(b, generation))
      continue;
    bool log_success = reg == BRJ_REG_OK && (b->state.reg != BRJ_REG_OK || address_changed);
    b->state.reg = reg;
    b->state.reg_error_status = status;
    if (reg == BRJ_REG_OK) {
      b->state.reg_time = time(NULL);
      failures = 0;
    } else if (failures < 6) {
      failures++;
    }
    if (log_success) {
      pthread_mutex_unlock(&b->mutex);
      log_message(b, 1, "Registered as \"%s\" with %s (from %s)", name, device_ip, local_ip);
      pthread_mutex_lock(&b->mutex);
    }

    int interval = reg == BRJ_REG_OK ? b->cfg.register_interval_s :
                   failures >= 6 ? 60 : b->cfg.retry_interval_s;
    struct timespec next;
    clock_gettime(CLOCK_MONOTONIC, &next);
    next.tv_sec += interval;
    while (current_round(b, generation) &&
           pthread_cond_timedwait(&b->changed, &b->mutex, &next) == 0) {}
  }
  pthread_mutex_unlock(&b->mutex);
  return NULL;
}

static bool stopped(void *ctx) {
  brj_buttons_t *b = ctx;
  pthread_mutex_lock(&b->mutex);
  bool result = b->stopping;
  pthread_mutex_unlock(&b->mutex);
  return result;
}

static bool lock_canceled(void *ctx) {
  brj_buttons_t *b = ctx;
  return stopped(b) || now_ms() >= b->lock_deadline;
}

static void *scan_worker(void *ctx) {
  brj_buttons_t *b = ctx;
  brj_skey_func_t f = b->job_func;
  const char *name = brj_skey_func_name(f);
  char host[1024] = {0}, err[256] = {0};
  int pages = 0;
  brj_scan_result_t result;

  log_message(b, 1, "Button %s pressed", name);
  bool locked = brj_devlock_wait(BRJ_DEV_SCAN, lock_canceled, b);
  if (!locked || lock_canceled(b)) {
    result = stopped(b) ? BRJ_SCAN_ERR_CANCELED : BRJ_SCAN_ERR_BUSY;
    if (result == BRJ_SCAN_ERR_BUSY) {
      strcpy(err, "scanner busy, button press ignored");
      log_message(b, 2, "%s", err);
    }
  } else if (!b->cfg.get_host || !b->cfg.get_host(b->cfg.host_ctx, host, sizeof(host))) {
    result = BRJ_SCAN_ERR_CONNECT;
    strcpy(err, "scanner host unavailable");
  } else {
    struct tm when;
    localtime_r(&b->pressed_at, &when);
    result = brj_button_run(&b->cfg, &b->job_conf, f, host, stopped, b,
                            &when, &pages, err, sizeof(err));
  }
  if (locked)
    brj_devlock_release();

  if (result == BRJ_SCAN_OK) {
    log_message(b, 1, "Button %s: %d page(s) saved to %s", name, pages, b->job_conf.folder);
  } else {
    if (!*err)
      snprintf(err, sizeof(err), "%s", brj_scan_result_str(result));
    if (pages > 0)
      log_message(b, 1, "Button %s: %s (%d page(s) saved)", name, err, pages);
    else
      log_message(b, 1, "Button %s: %s", name, err);
  }
  pthread_mutex_lock(&b->mutex);
  b->state.last_result = result;
  b->state.last_pages = pages;
  snprintf(b->state.last_error, sizeof(b->state.last_error), "%s", err);
  b->state.scanning = false;
  pthread_mutex_unlock(&b->mutex);
  return NULL;
}

static void handle_event(brj_buttons_t *b) {
  uint8_t data[255];
  struct sockaddr_in from;
  socklen_t from_len = sizeof(from);
  ssize_t len = recvfrom(b->event_fd, data, sizeof(data), 0,
                         (struct sockaddr *)&from, &from_len);
  if (len <= 0)
    return;

  pthread_mutex_lock(&b->mutex);
  if (b->stopping || !b->conf.enabled) {
    pthread_mutex_unlock(&b->mutex);
    return;
  }
  if (!b->peer_known || from.sin_addr.s_addr != b->peer.s_addr) {
    pthread_mutex_unlock(&b->mutex);
    log_message(b, 0, "Ignoring button event from an unregistered address");
    return;
  }

  brj_skey_event_t event;
  int64_t now = now_ms();
  if (!brj_skey_parse_event(data, (size_t)len, &event) ||
      strcmp(event.user, b->conf.lcd_name) ||
      !brj_skey_dedup_fresh(&b->dedup, from.sin_addr.s_addr, from.sin_port, event.seq,
                            now, b->cfg.dedup_window_ms)) {
    pthread_mutex_unlock(&b->mutex);
    return;
  }
  if (b->state.scanning) {
    pthread_mutex_unlock(&b->mutex);
    log_message(b, 1, "Button %s ignored while a button scan is running",
                brj_skey_func_name(event.func));
    return;
  }

  // A worker clears scanning as its final operation under the mutex.
  if (b->worker_started)
    pthread_join(b->worker, NULL);
  b->job_conf = b->conf;
  b->job_func = event.func;
  b->lock_deadline = now + b->cfg.lock_wait_ms;
  b->pressed_at = time(NULL);
  b->state.press_seen = true;
  b->state.last_func = event.func;
  b->state.last_press = b->pressed_at;
  b->state.last_pages = 0;
  b->state.last_error[0] = '\0';
  b->worker_started = pthread_create(&b->worker, NULL, scan_worker, b) == 0;
  b->state.scanning = b->worker_started;
  if (!b->worker_started) {
    b->state.last_result = BRJ_SCAN_ERR_IO;
    strcpy(b->state.last_error, "could not start button scan worker");
  }
  pthread_mutex_unlock(&b->mutex);
  if (!b->worker_started)
    log_message(b, 3, "Could not start button scan worker");
}

static void *listener_main(void *ctx) {
  brj_buttons_t *b = ctx;
  struct pollfd fds[] = {
    {.fd = b->event_fd, .events = POLLIN}, {.fd = b->wake[0], .events = POLLIN}
  };
  while (true) {
    int ready = poll(fds, 2, 250);
    if (ready < 0 && errno == EINTR)
      continue;
    if (ready < 0 || fds[1].revents)
      break;
    if (fds[0].revents & (POLLERR | POLLHUP | POLLNVAL)) {
      int error = 0;
      socklen_t error_len = sizeof(error);
      if (getsockopt(b->event_fd, SOL_SOCKET, SO_ERROR, &error, &error_len))
        error = errno;
      const char *why = error ? strerror(error) : "socket closed";
      pthread_mutex_lock(&b->mutex);
      if (!b->stopping) {
        b->state.listening = false;
        snprintf(b->state.listen_error, sizeof(b->state.listen_error),
                 "listener stopped: %s", why);
      }
      pthread_mutex_unlock(&b->mutex);
      log_message(b, 3, "Scan-button listener stopped: %s", why);
      break;
    }
    if (fds[0].revents & POLLIN)
      handle_event(b);
  }
  return NULL;
}

brj_buttons_t *brj_buttons_start(const brj_buttons_cfg_t *c, const brj_buttons_conf_t *conf) {
  brj_buttons_t *b = calloc(1, sizeof(*b));
  if (!b)
    return NULL;
  b->cfg = *c;
  b->conf = *conf;
  b->event_fd = b->wake[0] = b->wake[1] = -1;
  if (pthread_mutex_init(&b->mutex, NULL) != 0) {
    free(b);
    return NULL;
  }
  pthread_condattr_t attr;
  int error = pthread_condattr_init(&attr);
  if (!error) {
    error = pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
    if (!error)
      error = pthread_cond_init(&b->changed, &attr);
    pthread_condattr_destroy(&attr);
  }
  if (error) {
    pthread_mutex_destroy(&b->mutex);
    free(b);
    return NULL;
  }

  b->state.reg = conf->enabled ? BRJ_REG_ERROR : BRJ_REG_OFF;
  b->event_fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
  struct sockaddr_in addr = {.sin_family = AF_INET, .sin_port = htons(c->event_port)};
  if (b->event_fd < 0) {
    snprintf(b->state.listen_error, sizeof(b->state.listen_error),
             "could not create listener socket: %s", strerror(errno));
    log_message(b, 3, "Could not create scan-button UDP socket: %s", strerror(errno));
    return b;
  }
  if (bind(b->event_fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
    int error = errno;
    if (error == EADDRINUSE)
      snprintf(b->state.listen_error, sizeof(b->state.listen_error),
               "port %d is in use (is brscan-skey running?)", c->event_port);
    else
      snprintf(b->state.listen_error, sizeof(b->state.listen_error),
               "could not bind UDP port %d: %s", c->event_port, strerror(error));
    log_message(b, 3, "Scan-button listener: %s", b->state.listen_error);
    close(b->event_fd);
    b->event_fd = -1;
    return b;
  }
  if (pipe2(b->wake, O_CLOEXEC) < 0) {
    snprintf(b->state.listen_error, sizeof(b->state.listen_error),
             "listener setup failed: %s", strerror(errno));
    log_message(b, 3, "Could not prepare scan-button listener: %s", strerror(errno));
    close(b->event_fd);
    b->event_fd = -1;
    return b;
  }
  b->listener_started = pthread_create(&b->listener, NULL, listener_main, b) == 0;
  if (!b->listener_started) {
    snprintf(b->state.listen_error, sizeof(b->state.listen_error),
             "listener thread failed to start");
    log_message(b, 3, "Could not start scan-button listener");
    close(b->event_fd);
    b->event_fd = -1;
    return b;
  }
  b->state.listening = true;
  b->state.reg = conf->enabled ? BRJ_REG_PENDING : BRJ_REG_OFF;
  b->registrar_started = pthread_create(&b->registrar, NULL, registrar_main, b) == 0;
  if (!b->registrar_started) {
    b->state.reg = conf->enabled ? BRJ_REG_ERROR : BRJ_REG_OFF;
    log_message(b, 3, "Could not start scan-button registrar");
  }
  return b;
}

void brj_buttons_set_conf(brj_buttons_t *b, const brj_buttons_conf_t *conf) {
  pthread_mutex_lock(&b->mutex);
  bool changed_name = strcmp(b->conf.lcd_name, conf->lcd_name) != 0;
  b->conf = *conf;
  b->generation++;
  if (!conf->enabled) {
    b->peer_known = false;
    b->state.reg = BRJ_REG_OFF;
  } else if (!b->registrar_started) {
    b->state.reg = BRJ_REG_ERROR;
  } else if (changed_name || b->state.reg == BRJ_REG_OFF) {
    b->state.reg = BRJ_REG_PENDING;
  }
  b->state.reg_error_status = 0;
  pthread_cond_signal(&b->changed);
  pthread_mutex_unlock(&b->mutex);
}

void brj_buttons_get_state(brj_buttons_t *b, brj_buttons_state_t *st) {
  pthread_mutex_lock(&b->mutex);
  *st = b->state;
  pthread_mutex_unlock(&b->mutex);
}

void brj_buttons_stop(brj_buttons_t *b) {
  if (!b)
    return;
  pthread_mutex_lock(&b->mutex);
  b->stopping = true;
  pthread_cond_signal(&b->changed);
  pthread_mutex_unlock(&b->mutex);
  // Closing the write end wakes both polls without either thread consuming
  // the other thread's wakeup.
  if (b->wake[1] >= 0)
    close(b->wake[1]);
  if (b->listener_started)
    pthread_join(b->listener, NULL);
  if (b->registrar_started)
    pthread_join(b->registrar, NULL);
  if (b->worker_started)
    pthread_join(b->worker, NULL);
  brj_button_commands_stop_logging(&b->cfg);
  if (b->event_fd >= 0)
    close(b->event_fd);
  if (b->wake[0] >= 0)
    close(b->wake[0]);
  pthread_cond_destroy(&b->changed);
  pthread_mutex_destroy(&b->mutex);
  free(b);
}
