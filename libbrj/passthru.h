// SPDX-License-Identifier: GPL-3.0-or-later
// Pass-through: buffer PWG raster pages from the service, spool them to a
// PWG raster file and submit it to the printer's own IPP endpoint with
// Print-Job, retrying transient failures.
#ifndef BRJ_PASSTHRU_H
#define BRJ_PASSTHRU_H

#include <stdbool.h>
#include <stddef.h>
#include <cups/cups.h>
#include <cups/raster.h>

typedef struct brj_passthru_s brj_passthru_t;

typedef struct brj_passthru_cfg_s {
  const char *host; int port; const char *resource;   // "BRWxxxxxxxxxxxx.local", 631, "/ipp/print"
  const char *spool_dir;                              // created if missing
  int max_attempts;                                   // 3
  int retry_delay_ms;                                 // 10000 (tests pass 0)
  bool (*canceled)(void *ctx);                        // checked during connect, I/O and retries
  void *cancel_ctx;
} brj_passthru_cfg_t;

typedef struct brj_passthru_job_s {
  const char *job_name, *user;
  const char *media;           // PWG name
  const char *media_type;      // PWG keyword (see brj_passthru_media_type)
  bool borderless;             // sends zero margins
  const char *sides;           // "one-sided" | "two-sided-long-edge" | "two-sided-short-edge"
  const char *color_mode;      // "color" | "monochrome"
  ipp_quality_t quality;
  int copies;
} brj_passthru_job_t;

// Starts a job: creates the spool directory and spool file. NULL on error.
brj_passthru_t *brj_passthru_begin(const brj_passthru_cfg_t *cfg,
                                   const brj_passthru_job_t *job);
// Starts the next page; page_number (1-based) is used only in error
// messages. For two-sided-long-edge jobs every second page (counted by
// libbrj) is rotated 180 degrees at end_page, so its header must have
// whole-byte pixels.
bool brj_passthru_start_page(brj_passthru_t *p, const cups_page_header2_t *hdr,
                             unsigned page_number);
// Stores one line of cupsBytesPerLine bytes at row y.
bool brj_passthru_write_line(brj_passthru_t *p, unsigned y,
                             const unsigned char *line);
// Writes the buffered page to the spool file.
bool brj_passthru_end_page(brj_passthru_t *p);
// Submits the spooled job, retrying per cfg. Always frees p and deletes the
// spool file. On failure, errbuf (if given) says why.
bool brj_passthru_finish(brj_passthru_t *p, char *errbuf, size_t errlen);
// Frees p and deletes the spool file without sending anything. NULL is ok.
void brj_passthru_abort(brj_passthru_t *p);
// The device's own IPP takes only stationery, stationery-inkjet and
// photographic-glossy. Returns the nearest of those for a PWG media type
// (NULL for NULL; stationery for an unknown type).
const char *brj_passthru_media_type(const char *type);
// True for statuses worth retrying (printer busy / temporarily unavailable).
bool brj_passthru_should_retry(ipp_status_t status);

#endif
