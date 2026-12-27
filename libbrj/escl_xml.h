// SPDX-License-Identifier: GPL-3.0-or-later
// eSCL capabilities, status and ScanSettings for the model's scanner.
#ifndef BRJ_ESCL_XML_H
#define BRJ_ESCL_XML_H

#include "scan.h"

typedef enum { BRJ_ESCL_PNG, BRJ_ESCL_JPEG } brj_escl_format_t;

const char *brj_escl_format_mime(brj_escl_format_t f);

typedef struct brj_escl_settings_s {
  brj_scan_request_t rq; // FLATBED or ADF; compat: neutral brightness and contrast
  brj_escl_format_t format;
} brj_escl_settings_t;

// 0 on success, 400 for an invalid document, 409 for unsupported settings.
int brj_escl_parse_settings(const brj_model_t *m, const char *xml, size_t len,
                            brj_escl_settings_t *out, char *err, size_t errlen);

// NUL-terminated XML owned by the caller, or NULL on allocation failure.
char *brj_escl_caps_xml(const brj_model_t *m, const char *uuid, const char *admin_uri);

typedef enum { BRJ_ESCL_IDLE, BRJ_ESCL_PROCESSING, BRJ_ESCL_DOWN } brj_escl_state_t;
typedef enum { BRJ_ESCL_ADF_UNKNOWN, BRJ_ESCL_ADF_LOADED, BRJ_ESCL_ADF_EMPTY } brj_escl_adf_t;
typedef enum {
  BRJ_ESCL_JOB_PROCESSING, BRJ_ESCL_JOB_COMPLETED, BRJ_ESCL_JOB_ABORTED, BRJ_ESCL_JOB_CANCELED
} brj_escl_job_state_t;

typedef struct brj_escl_job_info_s {
  char uuid[37];
  brj_escl_job_state_t state;
  unsigned age_s, images_completed, images_to_transfer;
} brj_escl_job_info_t;

typedef struct brj_escl_status_s {
  brj_escl_state_t state;
  brj_escl_adf_t adf;             // UNKNOWN omits AdfState
  const brj_escl_job_info_t *job; // NULL emits an empty Jobs element
} brj_escl_status_t;

// NUL-terminated XML owned by the caller, or NULL on allocation failure.
char *brj_escl_status_xml(const brj_escl_status_t *st);

#endif
