// SPDX-License-Identifier: GPL-3.0-or-later
// One scan session over TCP 54921 (scan.md §6): Q connection, then I,
// D ADF (glass only), X and the image chunks. Pages go to a callback. A model
// from brj_model_j470dw_scan follows a Windows driver instead (scan.md §9).
#ifndef BRJ_SCAN_H
#define BRJ_SCAN_H

#include <stdbool.h>
#include <stddef.h>

#include "model.h"
#include "scan_page.h"
#include "scan_proto.h"

typedef enum { BRJ_SCAN_SRC_AUTO, BRJ_SCAN_SRC_FLATBED, BRJ_SCAN_SRC_ADF } brj_scan_source_t;

typedef struct brj_scan_request_s {
  brj_scan_source_t source;
  brj_scan_mode_t mode;
  int dpi;                  // must be in caps->resolutions
  int brightness, contrast; // 0..100, 50 = neutral
  brj_scan_area_t area;     // {0,0,0,0} = whole source; compat: glass only otherwise
} brj_scan_request_t;

// AUTO, COLOR, 300 dpi, 50, 50, whole source.
void brj_scan_request_default(brj_scan_request_t *rq);

typedef enum {
  BRJ_SCAN_OK,
  BRJ_SCAN_ERR_INVALID,
  BRJ_SCAN_ERR_CONNECT,
  BRJ_SCAN_ERR_BUSY,
  BRJ_SCAN_ERR_FEEDER_EMPTY,
  BRJ_SCAN_ERR_FEEDER_LOADED,
  BRJ_SCAN_ERR_PROTOCOL,
  BRJ_SCAN_ERR_DEVICE,
  BRJ_SCAN_ERR_IO,
  BRJ_SCAN_ERR_TIMEOUT,
  BRJ_SCAN_ERR_CANCELED,
  BRJ_SCAN_ERR_SINK
} brj_scan_result_t;

const char *brj_scan_result_str(brj_scan_result_t r);

// Checks what needs no scanner: dpi, brightness, contrast, mode, source and
// the area's shape. false (err set) on the first problem. brj_scan_run calls it
// too.
bool brj_scan_request_check(const brj_model_t *m, const brj_scan_request_t *rq, char *err,
                            size_t errlen);

typedef struct brj_scan_opts_s {
  int port;               // BRJ_SCAN_PORT
  int connect_timeout_ms; // 5000 per connection, including resolution
  int reply_timeout_ms;   // 10000: greeting, Q, I, D replies
  int data_timeout_ms;    // 60000: silence between image bytes (ADF page changes)
  bool (*canceled)(void *ctx);
  void *cancel_ctx;
  // Called once after source and area validation, immediately before X.
  void (*on_started)(void *ctx, bool from_adf);
  void *started_ctx;
} brj_scan_opts_t;

void brj_scan_opts_default(brj_scan_opts_t *o);

// Read feeder state with a single colour lease at 300 dpi.
brj_scan_result_t brj_scan_probe(const brj_model_t *m, const char *host,
                                 const brj_scan_opts_t *o, bool *adf_loaded,
                                 char *err, size_t errlen);

// Called once per finished page, in order; pg is freed after it returns.
// false aborts the scan (ERR_SINK).
typedef bool (*brj_scan_page_fn)(void *ctx, const brj_scan_page_t *pg);

// Runs one scan session. Pages already delivered stay delivered whatever the
// result; a page in progress is never delivered.
brj_scan_result_t brj_scan_run(const brj_model_t *m, const char *host, const brj_scan_opts_t *o,
                               const brj_scan_request_t *rq, brj_scan_page_fn on_page, void *ctx,
                               char *err, size_t errlen);

#endif
