// SPDX-License-Identifier: GPL-3.0-or-later
// eSCL job core shared by the HTTP service and tests.
#ifndef BRJ_ESCL_H
#define BRJ_ESCL_H

#include "escl_xml.h"

typedef brj_scan_result_t (*brj_escl_run_fn)(const brj_model_t *, const char *host,
    const brj_scan_opts_t *, const brj_scan_request_t *, brj_scan_page_fn, void *,
    char *err, size_t errlen);
typedef brj_scan_result_t (*brj_escl_probe_fn)(const brj_model_t *, const char *host,
    const brj_scan_opts_t *, bool *adf_loaded, char *err, size_t errlen);

typedef struct brj_escl_cfg_s {
  const brj_model_t *model;
  const char *spool_dir; // Dedicated directory, emptied at startup and shutdown.
  int scan_port;
  bool (*get_host)(void *ctx, char *buf, size_t len);
  void *host_ctx;
  brj_escl_run_fn run;
  brj_escl_probe_fn probe;
  void (*log)(void *ctx, int level, const char *msg); // debug, info, warn, error (0–3)
  void *log_ctx;
  int start_timeout_ms;
  int unserved_timeout_ms;
  int finished_ttl_ms;
  int adf_cache_ms;
  int probe_wait_ms;
  int tick_ms;
} brj_escl_cfg_t;

void brj_escl_cfg_default(brj_escl_cfg_t *c);

typedef struct brj_escl_s brj_escl_t;
brj_escl_t *brj_escl_new(const brj_escl_cfg_t *c);
// Stop other callers first. Cancels and joins the worker, then empties the spool.
void brj_escl_free(brj_escl_t *e);

// A prompt callback that checks whether the HTTP client has gone.
typedef bool (*brj_escl_gone_fn)(void *ctx);

// Returns 201 with a UUID, or 400, 409, 500 or 503 with an error message.
int brj_escl_start_job(brj_escl_t *e, const char *xml, size_t len,
                       brj_escl_gone_fn gone, void *gone_ctx,
                       char uuid[37], char *err, size_t errlen);
// On 200, send the file at path with the returned MIME type, then acknowledge
// it with document_sent. A retry can get the same page until it is acknowledged.
int brj_escl_next_document(brj_escl_t *e, const char *uuid, brj_escl_gone_fn gone,
                           void *gone_ctx, char *path, size_t pathlen, const char **mime);
void brj_escl_document_sent(brj_escl_t *e, const char *uuid, const char *path);
int brj_escl_delete_job(brj_escl_t *e, const char *uuid); // 200 or 404
char *brj_escl_status(brj_escl_t *e); // ScannerStatus XML, malloc'd

#endif
