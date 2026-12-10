// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef BRJ_BUTTONS_H
#define BRJ_BUTTONS_H

#include <time.h>

#include "buttons_conf.h"

typedef brj_scan_result_t (*brj_buttons_run_fn)(const brj_model_t *, const char *host,
    const brj_scan_opts_t *, const brj_scan_request_t *, brj_scan_page_fn, void *,
    char *err, size_t errlen);

typedef struct brj_buttons_cfg_s {
  const brj_model_t *model;
  bool (*get_host)(void *ctx, char *buf, size_t len);
  void *host_ctx;
  int snmp_port, event_port, scan_port;
  const char *community;
  int register_interval_s, retry_interval_s, reply_timeout_ms;
  int dedup_window_ms, lock_wait_ms;
  brj_buttons_run_fn run;
  void (*log)(void *ctx, int level, const char *msg);
  void *log_ctx;
} brj_buttons_cfg_t;

void brj_buttons_cfg_default(brj_buttons_cfg_t *c);

typedef enum {
  BRJ_REG_OFF, BRJ_REG_PENDING, BRJ_REG_OK, BRJ_REG_NO_REPLY, BRJ_REG_ERROR, BRJ_REG_NO_HOST
} brj_reg_state_t;

typedef struct {
  bool listening;
  char listen_error[160];  // Why listening is false, for the web page.
  brj_reg_state_t reg;
  int reg_error_status;
  char device_ip[16], local_ip[16];
  time_t reg_time;  // Last successful registration, or 0.
  bool press_seen;
  brj_skey_func_t last_func;
  time_t last_press;
  bool scanning;
  brj_scan_result_t last_result;
  int last_pages;
  char last_error[256];
} brj_buttons_state_t;

typedef struct brj_buttons_s brj_buttons_t;

// The handle remains usable if the event port cannot be bound.
brj_buttons_t *brj_buttons_start(const brj_buttons_cfg_t *c, const brj_buttons_conf_t *conf);
void brj_buttons_set_conf(brj_buttons_t *b, const brj_buttons_conf_t *conf);
void brj_buttons_get_state(brj_buttons_t *b, brj_buttons_state_t *st);
// Cancels any scan and joins the listener, registrar, and worker.
void brj_buttons_stop(brj_buttons_t *b);

#endif
