// SPDX-License-Identifier: GPL-3.0-or-later
#define _POSIX_C_SOURCE 200809L
#include "passthru.h"
#include "net.h"
#include "raster_util.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define BRJ_CONNECT_TIMEOUT_MS 30000
#define BRJ_IPP_IO_TIMEOUT_MS 30000

struct brj_passthru_s {
  // Copies of the configuration and job attributes.
  char *host, *resource;
  int port, max_attempts, retry_delay_ms;
  bool (*canceled)(void *ctx);
  void *cancel_ctx;
  char *job_name, *user, *media, *media_type, *sides, *color_mode;
  ipp_quality_t quality;
  int copies;
  bool borderless;

  // Spool file.
  char spool_path[PATH_MAX];
  int fd;
  cups_raster_t *ras;
  unsigned pages;

  // Current page.
  bool in_page, rotate;
  cups_page_header2_t hdr;
  unsigned char *buf;
  size_t buf_len;

  // First error seen while building the job.
  bool failed;
  char err[256];
};

static void set_err(brj_passthru_t *p, const char *fmt, ...) {
  if (p->failed)
    return; // keep the first error
  p->failed = true;
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(p->err, sizeof(p->err), fmt, ap);
  va_end(ap);
}

static char *dup_or_null(const char *s) { return s ? strdup(s) : NULL; }

// mkdir -p with mode 0700 for any component it creates.
static bool make_dirs(const char *dir) {
  char path[PATH_MAX];
  if (snprintf(path, sizeof(path), "%s", dir) >= (int)sizeof(path))
    return false;
  for (char *s = path + 1; *s; s++) {
    if (*s != '/')
      continue;
    *s = '\0';
    if (mkdir(path, 0700) != 0 && errno != EEXIST)
      return false;
    *s = '/';
  }
  if (mkdir(path, 0700) != 0 && errno != EEXIST)
    return false;
  struct stat st;
  return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static ssize_t spool_write(void *ctx, unsigned char *data, size_t len) {
  brj_passthru_t *p = ctx;
  size_t done = 0;
  while (done < len) {
    ssize_t n = write(p->fd, data + done, len - done);
    if (n < 0 && errno == EINTR)
      continue;
    if (n <= 0)
      return -1;
    done += (size_t)n;
  }
  return (ssize_t)len;
}

static void sleep_ms(int ms) {
  if (ms <= 0)
    return;
  struct timespec ts = {ms / 1000, (long)(ms % 1000) * 1000000L};
  while (nanosleep(&ts, &ts) != 0 && errno == EINTR)
    ;
}

static bool is_canceled(const brj_passthru_t *p) {
  return p->canceled && p->canceled(p->cancel_ctx);
}

static long long mono_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

typedef struct {
  brj_passthru_t *job;
  long long deadline;
  int error;
} io_wait_t;

static int continue_io(http_t *http, void *ctx) {
  (void)http;
  io_wait_t *wait = ctx;
  if (is_canceled(wait->job))
    wait->error = ECANCELED;
  else if (mono_ms() >= wait->deadline)
    wait->error = ETIMEDOUT;
  return wait->error == 0;
}

// Retry waits must not outlive a cancel; slice the sleep and check.
static bool sleep_cancelable(const brj_passthru_t *p, int ms) {
  for (int left = ms; left > 0; left -= 50) {
    if (is_canceled(p))
      return true;
    sleep_ms(left < 50 ? left : 50);
  }
  return is_canceled(p);
}

static void destroy(brj_passthru_t *p) {
  if (!p)
    return;
  if (p->ras)
    cupsRasterClose(p->ras);
  if (p->fd >= 0)
    close(p->fd);
  if (p->spool_path[0])
    unlink(p->spool_path);
  free(p->buf);
  free(p->host);
  free(p->resource);
  free(p->job_name);
  free(p->user);
  free(p->media);
  free(p->media_type);
  free(p->sides);
  free(p->color_mode);
  free(p);
}

bool brj_passthru_should_retry(ipp_status_t status) {
  return status == IPP_STATUS_ERROR_BUSY ||
         status == IPP_STATUS_ERROR_SERVICE_UNAVAILABLE ||
         status == IPP_STATUS_ERROR_TEMPORARY;
}

brj_passthru_t *brj_passthru_begin(const brj_passthru_cfg_t *cfg,
                                   const brj_passthru_job_t *job) {
  if (!cfg || !job || !cfg->host || !cfg->resource || !cfg->spool_dir)
    return NULL;
  brj_passthru_t *p = calloc(1, sizeof(*p));
  if (!p)
    return NULL;
  p->fd = -1;
  p->host = strdup(cfg->host);
  p->resource = strdup(cfg->resource);
  p->port = cfg->port;
  p->max_attempts = cfg->max_attempts > 0 ? cfg->max_attempts : 1;
  p->retry_delay_ms = cfg->retry_delay_ms;
  p->canceled = cfg->canceled;
  p->cancel_ctx = cfg->cancel_ctx;
  p->job_name = dup_or_null(job->job_name);
  p->user = dup_or_null(job->user);
  p->media = dup_or_null(job->media);
  p->media_type = dup_or_null(brj_passthru_media_type(job->media_type));
  p->borderless = job->borderless;
  p->sides = dup_or_null(job->sides);
  p->color_mode = dup_or_null(job->color_mode);
  p->quality = job->quality;
  p->copies = job->copies;

  if (!p->host || !p->resource || !make_dirs(cfg->spool_dir) ||
      snprintf(p->spool_path, sizeof(p->spool_path), "%s/brj-job-XXXXXX",
               cfg->spool_dir) >= (int)sizeof(p->spool_path)) {
    p->spool_path[0] = '\0';
    destroy(p);
    return NULL;
  }
  p->fd = mkstemp(p->spool_path);
  if (p->fd < 0) {
    p->spool_path[0] = '\0';
    destroy(p);
    return NULL;
  }
  p->ras = cupsRasterOpenIO(spool_write, p, CUPS_RASTER_WRITE_PWG);
  if (!p->ras) {
    destroy(p);
    return NULL;
  }
  return p;
}

bool brj_passthru_start_page(brj_passthru_t *p, const cups_page_header2_t *hdr,
                             unsigned page_number) {
  if (!p || !hdr || p->failed)
    return false;
  if (p->in_page) {
    set_err(p, "page %u started before the previous page ended", page_number);
    return false;
  }
  if (hdr->cupsWidth == 0 || hdr->cupsHeight == 0 || hdr->cupsBytesPerLine == 0) {
    set_err(p, "page %u has an empty raster header", page_number);
    return false;
  }
  // The device reports pwg-raster-document-sheet-back=Rotated: back sides
  // of long-edge (non-tumble) duplex are rotated 180 degrees, short-edge
  // back sides are not (PWG 5102.4). Parity comes from our own page count,
  // since PAPPL passes 0 for every copy of an image job.
  unsigned sheet_side = p->pages + 1;
  p->rotate = p->sides && strcmp(p->sides, "two-sided-long-edge") == 0 &&
              sheet_side % 2 == 0;
  if (p->rotate && (hdr->cupsBitsPerPixel % 8 != 0 ||
                    hdr->cupsBytesPerLine !=
                        hdr->cupsWidth * (hdr->cupsBitsPerPixel / 8))) {
    set_err(p, "page %u: cannot rotate %u-bit pixels", page_number,
            hdr->cupsBitsPerPixel);
    return false;
  }

  size_t len = (size_t)hdr->cupsBytesPerLine * hdr->cupsHeight;
  if (len > p->buf_len) {
    unsigned char *b = realloc(p->buf, len);
    if (!b) {
      set_err(p, "out of memory for page %u (%zu bytes)", page_number, len);
      return false;
    }
    p->buf = b;
    p->buf_len = len;
  }
  // Lines never written stay blank: 0 is white in K/CMYK, 0xFF elsewhere.
  bool zero_white = hdr->cupsColorSpace == CUPS_CSPACE_K ||
                    hdr->cupsColorSpace == CUPS_CSPACE_CMYK ||
                    hdr->cupsColorSpace == CUPS_CSPACE_DEVICE4;
  memset(p->buf, zero_white ? 0x00 : 0xFF, len);
  p->hdr = *hdr;
  // The device trusts the PWG raster header's duplex fields. PAPPL's page
  // header does not carry the job's sides, so stamp them from the job.
  p->hdr.Duplex = p->sides && strcmp(p->sides, "one-sided") != 0;
  p->hdr.Tumble = p->sides && strcmp(p->sides, "two-sided-short-edge") == 0;
  p->in_page = true;
  return true;
}

bool brj_passthru_write_line(brj_passthru_t *p, unsigned y,
                             const unsigned char *line) {
  if (!p || !line || p->failed || !p->in_page)
    return false;
  if (y >= p->hdr.cupsHeight) {
    set_err(p, "line %u is past the page height %u", y, p->hdr.cupsHeight);
    return false;
  }
  memcpy(p->buf + (size_t)y * p->hdr.cupsBytesPerLine, line,
         p->hdr.cupsBytesPerLine);
  return true;
}

bool brj_passthru_end_page(brj_passthru_t *p) {
  if (!p || p->failed || !p->in_page)
    return false;
  p->in_page = false;
  if (p->rotate)
    brj_rotate_page_180(p->buf, p->hdr.cupsWidth, p->hdr.cupsHeight,
                        p->hdr.cupsBitsPerPixel / 8);
  unsigned len = p->hdr.cupsBytesPerLine * p->hdr.cupsHeight;
  if (!cupsRasterWriteHeader2(p->ras, &p->hdr) ||
      cupsRasterWritePixels(p->ras, p->buf, len) != len) {
    set_err(p, "cannot write page %u to the spool file: %s", p->pages + 1,
            strerror(errno));
    return false;
  }
  p->pages++;
  return true;
}

const char *brj_passthru_media_type(const char *type) {
  static const char *const map[][2] = {
      {"stationery", "stationery"},
      {"stationery-heavyweight", "stationery"},
      {"stationery-inkjet", "stationery-inkjet"},
      {"photographic-matte", "stationery-inkjet"}, // Brother's BP60 = Inkjet
      {"photographic-glossy", "photographic-glossy"},
      {"photographic-high-gloss", "photographic-glossy"},
      {"transparency", "stationery-inkjet"}, // least ink of the three
  };
  if (!type)
    return NULL;
  for (size_t i = 0; i < sizeof map / sizeof map[0]; i++)
    if (strcmp(type, map[i][0]) == 0)
      return map[i][1];
  return "stationery";
}

static ipp_t *build_request(const brj_passthru_t *p) {
  char uri[1024];
  httpAssembleURI(HTTP_URI_CODING_ALL, uri, sizeof(uri), "ipp", NULL, p->host,
                  p->port, p->resource);
  ipp_t *req = ippNewRequest(IPP_OP_PRINT_JOB);
  ippAddString(req, IPP_TAG_OPERATION, IPP_TAG_URI, "printer-uri", NULL, uri);
  ippAddString(req, IPP_TAG_OPERATION, IPP_TAG_NAME, "requesting-user-name",
               NULL, p->user ? p->user : cupsUser());
  if (p->job_name)
    ippAddString(req, IPP_TAG_OPERATION, IPP_TAG_NAME, "job-name", NULL,
                 p->job_name);
  ippAddString(req, IPP_TAG_OPERATION, IPP_TAG_MIMETYPE, "document-format",
               NULL, "image/pwg-raster");

  pwg_media_t *pm = p->media ? pwgMediaForPWG(p->media) : NULL;
  if (pm && p->media_type) {
    // media-type needs media-col; media-col and media are mutually exclusive.
    ipp_t *col = ippNew(), *size = ippNew();
    ippAddInteger(size, IPP_TAG_ZERO, IPP_TAG_INTEGER, "x-dimension", pm->width);
    ippAddInteger(size, IPP_TAG_ZERO, IPP_TAG_INTEGER, "y-dimension", pm->length);
    ippAddCollection(col, IPP_TAG_ZERO, "media-size", size);
    if (p->borderless) {
      static const char *const sides[] = {
          "media-top-margin", "media-bottom-margin", "media-left-margin",
          "media-right-margin"};
      for (size_t i = 0; i < 4; i++)
        ippAddInteger(col, IPP_TAG_ZERO, IPP_TAG_INTEGER, sides[i], 0);
    }
    ippAddString(col, IPP_TAG_ZERO, IPP_TAG_KEYWORD, "media-type", NULL,
                 p->media_type);
    ippAddCollection(req, IPP_TAG_JOB, "media-col", col);
    ippDelete(size);
    ippDelete(col);
  } else if (p->media) {
    ippAddString(req, IPP_TAG_JOB, IPP_TAG_KEYWORD, "media", NULL, p->media);
  }
  if (p->sides)
    ippAddString(req, IPP_TAG_JOB, IPP_TAG_KEYWORD, "sides", NULL, p->sides);
  if (p->color_mode)
    ippAddString(req, IPP_TAG_JOB, IPP_TAG_KEYWORD, "print-color-mode", NULL,
                 p->color_mode);
  if (p->quality)
    ippAddInteger(req, IPP_TAG_JOB, IPP_TAG_ENUM, "print-quality", (int)p->quality);
  if (p->copies > 0)
    ippAddInteger(req, IPP_TAG_JOB, IPP_TAG_INTEGER, "copies", p->copies);
  return req;
}

typedef enum { SEND_OK, SEND_RETRY, SEND_FATAL, SEND_CANCELED } send_result_t;

// One Print-Job attempt. Retries only what cannot have printed anything:
// a failed connect, a refused request, or a retryable IPP status.
static send_result_t send_once(brj_passthru_t *p, off_t size, char *err,
                               size_t errlen) {
  http_t *http = brj_net_connect_ipp(p->host, p->port, BRJ_CONNECT_TIMEOUT_MS,
                                    p->canceled, p->cancel_ctx);
  if (!http) {
    if (errno == ECANCELED)
      return SEND_CANCELED;
    snprintf(err, errlen, "cannot connect to %s:%d: %s", p->host, p->port,
             strerror(errno));
    return SEND_RETRY;
  }

  io_wait_t wait = {p, mono_ms() + BRJ_IPP_IO_TIMEOUT_MS, 0};
  httpSetTimeout(http, 0.25, continue_io, &wait);
  ipp_t *req = build_request(p);
  // The HTTP length covers the IPP request as well as the document.
  http_status_t hs = cupsSendRequest(http, req, p->resource,
                                     ippLength(req) + (size_t)size);
  ippDelete(req);
  if (hs != HTTP_STATUS_CONTINUE) {
    snprintf(err, errlen, "%s:%d did not start receiving the document: %s",
             p->host, p->port, wait.error ? strerror(wait.error) : httpStatus(hs));
    httpClose(http);
    return is_canceled(p) ? SEND_CANCELED : SEND_RETRY;
  }

  unsigned char chunk[65536];
  size_t written = 0;
  bool sent = lseek(p->fd, 0, SEEK_SET) == 0;
  while (sent && hs == HTTP_STATUS_CONTINUE) {
    ssize_t n = read(p->fd, chunk, sizeof(chunk));
    if (n < 0 && errno == EINTR)
      continue;
    if (n < 0) {
      sent = false;
      break;
    }
    if (n == 0)
      break;
    wait.deadline = mono_ms() + BRJ_IPP_IO_TIMEOUT_MS;
    if (!continue_io(http, &wait)) {
      if (wait.error == ECANCELED && written == 0) {
        httpClose(http);
        return SEND_CANCELED;
      }
      break;
    }
    hs = cupsWriteRequestData(http, (const char *)chunk, (size_t)n);
    if (hs == HTTP_STATUS_CONTINUE)
      written += (size_t)n;
  }
  if (!sent) {
    snprintf(err, errlen, "cannot read the spool file: %s", strerror(errno));
    httpClose(http);
    return SEND_FATAL;
  }

  wait.deadline = mono_ms() + BRJ_IPP_IO_TIMEOUT_MS;
  ipp_t *resp = wait.error ? NULL : cupsGetResponse(http, p->resource);
  ipp_status_t st = cupsLastError();
  if (!resp) {
    // The document may have arrived and printed; never resend it.
    const char *detail = wait.error ? strerror(wait.error) : cupsLastErrorString();
    snprintf(err, errlen,
             "%s; delivery is unconfirmed, check the printout "
             "(not retried): %s",
             written == (size_t)size ? "document sent without an IPP response" :
                                      "document transfer interrupted",
             detail && *detail ? detail : "no response from printer");
    httpClose(http);
    return SEND_FATAL;
  }
  ippDelete(resp);
  httpClose(http);
  if (st <= IPP_STATUS_OK_EVENTS_COMPLETE)
    return SEND_OK;
  snprintf(err, errlen, "%s (%s)", ippErrorString(st), cupsLastErrorString());
  // A retryable refusal means the printer did not take the document.
  return brj_passthru_should_retry(st) ? SEND_RETRY : SEND_FATAL;
}

bool brj_passthru_finish(brj_passthru_t *p, char *errbuf, size_t errlen) {
  char dummy[1];
  if (!errbuf || errlen == 0) {
    errbuf = dummy;
    errlen = sizeof(dummy);
  }
  errbuf[0] = '\0';
  if (!p) {
    snprintf(errbuf, errlen, "no job");
    return false;
  }
  if (p->in_page)
    set_err(p, "page %u was not ended", p->pages + 1);
  else if (p->pages == 0)
    set_err(p, "job has no pages");
  if (!p->failed) {
    cupsRasterClose(p->ras); // flushes the stream
    p->ras = NULL;
  }
  struct stat st;
  if (!p->failed && fstat(p->fd, &st) != 0)
    set_err(p, "cannot stat the spool file: %s", strerror(errno));
  if (p->failed) {
    snprintf(errbuf, errlen, "%s", p->err);
    destroy(p);
    return false;
  }

  char err[256] = "";
  bool ok = false;
  int attempt;
  for (attempt = 1; attempt <= p->max_attempts; attempt++) {
    if (is_canceled(p)) {
      ok = true;
      break;
    }
    send_result_t r = send_once(p, st.st_size, err, sizeof(err));
    if (r == SEND_OK || r == SEND_CANCELED) {
      ok = true;
      break;
    }
    if (r == SEND_FATAL) {
      snprintf(errbuf, errlen, "pass-through job failed: %s", err);
      break;
    }
    if (attempt < p->max_attempts && sleep_cancelable(p, p->retry_delay_ms)) {
      ok = true; // canceled while waiting to retry
      break;
    }
  }
  if (!ok && attempt > p->max_attempts)
    snprintf(errbuf, errlen, "job not printed after %d attempts: %s",
             p->max_attempts, err);
  destroy(p);
  return ok;
}

void brj_passthru_abort(brj_passthru_t *p) { destroy(p); }
