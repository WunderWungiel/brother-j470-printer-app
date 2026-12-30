// SPDX-License-Identifier: GPL-3.0-or-later
// Native HBP job: PAPPL raster lines -> colour pipeline -> halftone -> HBP
// pages in a spool file; finish() sends the job to the device's raw port
// (9100). Mirrors brj_passthru_* so the driver can switch between them.
#ifndef BRJ_HBP_JOB_H
#define BRJ_HBP_JOB_H

#include "hbp_settings.h"
#include "head.h"

#include <cups/raster.h>
#include <stdbool.h>
#include <stddef.h>

typedef struct brj_hbp_job_s brj_hbp_job_t;

typedef struct brj_hbp_cfg_s {
  const char *host; int port;          // "BRWxxxxxxxxxxxx.local", 9100
  const char *spool_dir;               // created if missing; files named "brj-job-*"
  int max_attempts, retry_delay_ms;    // 3, 10000 (tests: delay 0)
  int connect_timeout_ms;              // per address; 0: 60000
  int io_timeout_ms;                   // fail when the device reads nothing this long; 0: 60000
  // After the last byte the device keeps the connection open while it works
  // through its buffer: 13-18 s for a two-page job. 0: 120000.
  int close_timeout_ms;
  // Print a page that repeats an earlier one, not blank, as a copy of it, dot
  // for dot: CUPS sends copies as further pages. Windows' method only.
  bool reuse_pages;
  const brj_head_t *head;              // print head data, copied; NULL: none
  bool (*canceled)(void *ctx); void *cancel_ctx; // checked during connect, send and retry
} brj_hbp_cfg_t;

// Starts a job: copies cfg and s, creates the spool file. copies < 1 is 1.
// collate: repeat the whole document (1 2 1 2); else each page, or each sheet
// of a two-sided job (1 1 2 2). NULL on error.
brj_hbp_job_t *brj_hbp_begin(const brj_hbp_cfg_t *cfg,
                             const brj_hbp_settings_t *s, int copies,
                             bool collate);
// hdr: 8-bit sRGB (24 bpp) or sGray (8 bpp), equal x/y resolution of 300
// or 600 dpi. page_number (1-based) is used only in error messages; sides
// come from libbrj's own page count.
bool brj_hbp_start_page(brj_hbp_job_t *j, const cups_page_header2_t *hdr,
                        unsigned page_number);
// After brj_hbp_start_page: the caller turned this page from landscape, the way
// Windows does. For jobs whose settings don't say so (s.landscape).
void brj_hbp_page_landscape(brj_hbp_job_t *j);
// Lines arrive top to bottom; skipped lines are white.
bool brj_hbp_write_line(brj_hbp_job_t *j, unsigned y, const unsigned char *line);
bool brj_hbp_end_page(brj_hbp_job_t *j);
// Sends prologue, the spooled pages with their copies (a two-sided job with
// an odd page count ends on a blank back), epilogue. Only failed connects are
// retried. A cancel before or during a write returns true, with a warning
// in errbuf if transfer started. After the last write, a lost connection,
// cancel, or close timeout leaves delivery unconfirmed and returns false.
// Always frees j and unlinks the spool.
bool brj_hbp_finish(brj_hbp_job_t *j, char *errbuf, size_t errlen);
// Same output as brj_hbp_finish, written to an open fd (a file or pipe)
// instead of the raw port; no connect, no retries, fd is not closed.
// Always frees j and unlinks the spool.
bool brj_hbp_finish_to_fd(brj_hbp_job_t *j, int fd, char *errbuf, size_t errlen);
// Frees j and unlinks the spool without sending anything. NULL is ok.
void brj_hbp_abort(brj_hbp_job_t *j);

#endif
