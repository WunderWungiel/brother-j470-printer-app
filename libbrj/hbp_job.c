// SPDX-License-Identifier: GPL-3.0-or-later
// Native HBP job (tests/test_hbp_job.c): plain (plain paper by Brother's method) or
// colour -> halftone (everything else) -> writer into a
// spool file of page sections; finish() frames them with the job prologue
// and epilogue and sends them to the raw port.
#define _POSIX_C_SOURCE 200809L
#include "hbp_job.h"
#include "color.h"
#include "halftone.h"
#include "hbp_writer.h"
#include "plain.h"
#include "net.h"
#include "util.h"

#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <poll.h>
#include <unistd.h>

#define CHUNK 65536

struct brj_hbp_job_s {
  char *host;
  int port, max_attempts, retry_delay_ms, connect_timeout_ms, io_timeout_ms;
  int close_timeout_ms;
  bool (*canceled)(void *ctx);
  void *cancel_ctx;
  brj_hbp_settings_t s; // the writer points here
  int copies;
  bool has_head;
  brj_head_t head;

  char spool_path[PATH_MAX];
  FILE *spool;
  brj_hbp_writer_t *w;
  unsigned pages;

  // Current page.
  bool in_page, rotate;
  cups_page_header2_t hdr;
  unsigned channels, next_y;
  brj_plain_t *plain;  // s.exact; then color, ht, pk and rot stay unused
  brj_color_t *color;
  brj_halftone_t *ht[4];
  unsigned np;
  size_t rb;           // packed bytes per plane row
  uint8_t *pk[4];      // packed rows of the current device row
  uint8_t *white;      // one white input line (for skipped lines)
  uint8_t **rot;       // rotate: dev_rows * np packed rows, NULL = blank
  unsigned dev_rows, rot_rows;

  bool failed;
  char err[256];
};

static void set_err(brj_hbp_job_t *j, const char *fmt, ...) {
  if (j->failed)
    return; // keep the first error
  j->failed = true;
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(j->err, sizeof j->err, fmt, ap);
  va_end(ap);
}

static void page_free(brj_hbp_job_t *j) {
  brj_plain_free(j->plain);
  j->plain = NULL;
  brj_color_free(j->color);
  j->color = NULL;
  for (int i = 0; i < 4; i++) {
    brj_halftone_free(j->ht[i]);
    j->ht[i] = NULL;
    free(j->pk[i]);
    j->pk[i] = NULL;
  }
  free(j->white);
  j->white = NULL;
  if (j->rot) {
    for (size_t i = 0; i < (size_t)j->dev_rows * j->np; i++)
      free(j->rot[i]);
    free(j->rot);
    j->rot = NULL;
  }
  j->rot_rows = 0;
  j->in_page = false;
}

static void destroy(brj_hbp_job_t *j) {
  if (!j)
    return;
  page_free(j);
  brj_hbp_writer_free(j->w);
  if (j->spool)
    fclose(j->spool);
  if (j->spool_path[0])
    unlink(j->spool_path);
  free(j->host);
  free(j);
}

static bool spool_write(void *ctx, const void *buf, size_t len) {
  brj_hbp_job_t *j = ctx;
  return fwrite(buf, 1, len, j->spool) == len;
}

brj_hbp_job_t *brj_hbp_begin(const brj_hbp_cfg_t *cfg,
                             const brj_hbp_settings_t *s, int copies) {
  if (!cfg || !s || !cfg->host || !cfg->spool_dir)
    return NULL;
  brj_hbp_job_t *j = calloc(1, sizeof *j);
  if (!j)
    return NULL;
  j->host = strdup(cfg->host);
  j->port = cfg->port;
  j->max_attempts = cfg->max_attempts > 0 ? cfg->max_attempts : 1;
  j->retry_delay_ms = cfg->retry_delay_ms;
  j->connect_timeout_ms =
      cfg->connect_timeout_ms > 0 ? cfg->connect_timeout_ms : 60000;
  j->io_timeout_ms = cfg->io_timeout_ms > 0 ? cfg->io_timeout_ms : 60000;
  j->close_timeout_ms =
      cfg->close_timeout_ms > 0 ? cfg->close_timeout_ms : 120000;
  j->canceled = cfg->canceled;
  j->cancel_ctx = cfg->cancel_ctx;
  j->s = *s;
  j->copies = copies > 0 ? copies : 1;
  if (cfg->head) {
    j->head = *cfg->head;
    j->has_head = true;
  }

  if (!j->host || !brj_make_dirs(cfg->spool_dir) ||
      snprintf(j->spool_path, sizeof j->spool_path, "%s/brj-job-XXXXXX",
               cfg->spool_dir) >= (int)sizeof j->spool_path) {
    j->spool_path[0] = '\0';
    destroy(j);
    return NULL;
  }
  int fd = mkstemp(j->spool_path);
  if (fd < 0) {
    j->spool_path[0] = '\0';
    destroy(j);
    return NULL;
  }
  j->spool = fdopen(fd, "w+b");
  if (!j->spool)
    close(fd);
  j->w = j->spool ? brj_hbp_writer_new(&j->s, spool_write, j) : NULL;
  if (!j->w) {
    destroy(j);
    return NULL;
  }
  return j;
}

bool brj_hbp_start_page(brj_hbp_job_t *j, const cups_page_header2_t *hdr,
                        unsigned page_number) {
  if (!j || !hdr || j->failed)
    return false;
  if (j->in_page) {
    set_err(j, "page %u started before the previous page ended", page_number);
    return false;
  }
  unsigned dpi = hdr->HWResolution[0];
  if (dpi != hdr->HWResolution[1] || (dpi != 300 && dpi != 600)) {
    set_err(j, "page %u: unsupported resolution %ux%u dpi", page_number,
            hdr->HWResolution[0], hdr->HWResolution[1]);
    return false;
  }
  cups_cspace_t cs = hdr->cupsColorSpace;
  unsigned ch = hdr->cupsBitsPerPixel / 8;
  bool rgb = cs == CUPS_CSPACE_SRGB || cs == CUPS_CSPACE_RGB ||
             cs == CUPS_CSPACE_ADOBERGB;
  bool gray = cs == CUPS_CSPACE_SW || cs == CUPS_CSPACE_W;
  if (hdr->cupsBitsPerColor != 8 || !((rgb && ch == 3) || (gray && ch == 1)) ||
      hdr->cupsWidth == 0 || hdr->cupsHeight == 0 ||
      hdr->cupsBytesPerLine < hdr->cupsWidth * ch) {
    set_err(j, "page %u: unsupported raster (%u-bit, color space %d)",
            page_number, hdr->cupsBitsPerPixel, (int)cs);
    return false;
  }

  const brj_hbp_settings_t *s = &j->s;
  j->hdr = *hdr;
  j->channels = ch;
  j->next_y = 0;
  j->np = s->color ? 4 : 1;
  j->rb = ((size_t)s->width_px * s->bits + 7) / 8;

  // Duplex: odd pages are fronts. Long-edge fronts are turned 180°.
  unsigned sheet_side = j->pages % 2 + 1;
  int side = s->duplex == BRJ_DUPLEX_NONE ? 0 : (int)sheet_side;
  j->rotate = s->duplex == BRJ_DUPLEX_LONG && side == 1;

  j->white = malloc(hdr->cupsBytesPerLine);
  if (s->exact)
    j->plain = brj_plain_new(s, hdr->cupsWidth, hdr->cupsHeight, dpi, ch,
                             j->has_head ? &j->head : NULL, j->rotate);
  else
    j->color = brj_color_new(s, hdr->cupsWidth, hdr->cupsHeight, dpi, ch);
  bool ok = (j->plain || j->color) && j->white;
  for (unsigned i = 0; i < j->np && ok && !j->plain; i++) {
    j->ht[i] = brj_halftone_new(s->width_px, s->levels, s->bits);
    j->pk[i] = malloc(j->rb);
    ok = j->ht[i] && j->pk[i];
  }

  // plain.c turns the page itself; here it takes a page of device rows.
  j->dev_rows = (unsigned)((unsigned long)s->layout->height_px * s->y_dpi / 600);
  if (ok && j->rotate && !j->plain) {
    j->rot = calloc((size_t)j->dev_rows * j->np, sizeof *j->rot);
    ok = j->rot != NULL;
  }
  if (!ok) {
    page_free(j);
    set_err(j, "out of memory for page %u", page_number);
    return false;
  }
  memset(j->white, 0xFF, hdr->cupsBytesPerLine);
  j->in_page = true;
  if (!brj_hbp_writer_page_begin(j->w, side, j->rotate)) {
    page_free(j);
    set_err(j, "cannot write page %u to the spool file", page_number);
    return false;
  }
  return true;
}

// One device row of ink from the colour pipeline.
static bool emit_row(void *ctx, const uint8_t *const *ink) {
  brj_hbp_job_t *j = ctx;
  const uint8_t *planes[4] = {0};
  bool any = false;
  for (unsigned i = 0; i < j->np; i++)
    if (brj_halftone_row(j->ht[i], ink[i], j->pk[i])) {
      planes[i] = j->pk[i];
      any = true;
    }
  if (!j->rotate)
    return brj_hbp_writer_row(j->w, any ? planes : NULL);
  if (j->rot_rows >= j->dev_rows)
    return true; // below the imageable area
  uint8_t **r = j->rot + (size_t)j->rot_rows++ * j->np;
  for (unsigned i = 0; i < j->np; i++)
    if (planes[i]) {
      r[i] = malloc(j->rb);
      if (!r[i])
        return false;
      memcpy(r[i], planes[i], j->rb);
    }
  return true;
}

static bool emit_plain(void *ctx, const uint8_t *const *planes) {
  brj_hbp_job_t *j = ctx;
  bool any = planes[0] || planes[1] || planes[2] || planes[3];
  return brj_hbp_writer_row(j->w, any ? planes : NULL);
}

static unsigned next_nozzle(void *ctx) {
  return brj_hbp_writer_next_nozzle(((brj_hbp_job_t *)ctx)->w);
}

bool brj_hbp_write_line(brj_hbp_job_t *j, unsigned y, const unsigned char *line) {
  if (!j || !line || j->failed || !j->in_page)
    return false;
  if (y >= j->hdr.cupsHeight || y < j->next_y) {
    set_err(j, "line %u out of order or past the page height %u", y,
            j->hdr.cupsHeight);
    return false;
  }
  for (; j->next_y <= y; j->next_y++) {
    const uint8_t *l = j->next_y == y ? line : j->white;
    if (j->plain ? !brj_plain_line(j->plain, l)
                 : !brj_color_line(j->color, l, emit_row, j)) {
      set_err(j, j->plain ? "out of memory for page %u"
                          : "cannot write page %u to the spool file",
              j->pages + 1);
      return false;
    }
  }
  return true;
}

// Reverses the order of the width bits-wide pixels of src into dst.
static void reverse_pixels(uint8_t *dst, const uint8_t *src, size_t rb,
                           unsigned width, unsigned bits) {
  memset(dst, 0, rb);
  unsigned mask = (1u << bits) - 1;
  for (unsigned i = 0; i < width; i++) {
    size_t sb = (size_t)(width - 1 - i) * bits, db = (size_t)i * bits;
    unsigned v = (src[sb / 8] >> (8 - bits - sb % 8)) & mask;
    dst[db / 8] |= (uint8_t)(v << (8 - bits - db % 8));
  }
}

static bool emit_rotated(brj_hbp_job_t *j) {
  for (unsigned r = j->dev_rows; r-- > 0;) {
    const uint8_t *planes[4] = {0};
    bool any = false;
    if (r < j->rot_rows) {
      uint8_t **row = j->rot + (size_t)r * j->np;
      for (unsigned i = 0; i < j->np; i++)
        if (row[i]) {
          reverse_pixels(j->pk[i], row[i], j->rb, j->s.width_px, j->s.bits);
          planes[i] = j->pk[i];
          any = true;
        }
    }
    if (!brj_hbp_writer_row(j->w, any ? planes : NULL))
      return false;
  }
  return true;
}

bool brj_hbp_end_page(brj_hbp_job_t *j) {
  if (!j || j->failed || !j->in_page)
    return false;
  errno = 0; // a failure without errno is an allocation or encoding one
  bool ok = j->plain ? brj_plain_finish(j->plain, emit_plain, next_nozzle, j)
                     : brj_color_flush(j->color, emit_row, j) &&
                           (!j->rotate || emit_rotated(j));
  ok = ok && brj_hbp_writer_page_end(j->w);
  int e = errno;
  page_free(j);
  if (!ok) {
    set_err(j, "cannot write page %u to the spool file: %s", j->pages + 1,
            e ? strerror(e) : "out of memory");
    return false;
  }
  j->pages++;
  return true;
}

// --- sending ---------------------------------------------------------------

typedef struct {
  int fd, timeout_ms, err;
  size_t sent;
  bool socket; // false: a file, written with write(2) and never drained
  const struct brj_hbp_job_s *job; // for cancel while a socket write blocks
} sink_t;

static bool sink_canceled(void *ctx);

static bool fd_write_all(int fd, const void *buf, size_t len) {
  const uint8_t *p = buf;
  while (len) {
    ssize_t n = write(fd, p, len);
    if (n < 0 && errno == EINTR)
      continue;
    if (n <= 0)
      return false;
    p += n;
    len -= (size_t)n;
  }
  return true;
}

static bool sink_write(void *ctx, const void *buf, size_t len) {
  sink_t *k = ctx;
  if (!(k->socket ? brj_net_write_all(k->fd, buf, len, k->timeout_ms,
                                      sink_canceled, (void *)k->job)
                  : fd_write_all(k->fd, buf, len))) {
    k->err = errno;
    return false;
  }
  k->sent += len;
  return true;
}

typedef struct {
  uint8_t *d;
  size_t n;
} membuf_t;

static bool mem_write(void *ctx, const void *buf, size_t len) {
  membuf_t *m = ctx;
  uint8_t *d = realloc(m->d, m->n + len);
  if (!d)
    return false;
  memcpy(d + m->n, buf, len);
  m->d = d;
  m->n += len;
  return true;
}

static bool is_canceled(const brj_hbp_job_t *j) {
  return j->canceled && j->canceled(j->cancel_ctx);
}

static bool sink_canceled(void *ctx) { return ctx && is_canceled(ctx); }

typedef enum {
  SEND_OK, SEND_CANCELED, SEND_LOST, SEND_SPOOL,
  SEND_UNCONFIRMED, // every byte written, but no clean peer close
} send_result_t;

// A failed write: cancelled while the device was stalled, or a lost link.
static send_result_t write_failed(const sink_t *k) {
  return k->err == ECANCELED ? SEND_CANCELED : SEND_LOST;
}

// After everything is written, wait for a clean close from the device.
static bool drain(sink_t *k) {
  if (shutdown(k->fd, SHUT_WR) != 0) {
    k->err = errno;
    return false;
  }
  // A fixed deadline: a chatty device can't hold us here.
  int64_t deadline = brj_now_ms() + k->job->close_timeout_ms;
  uint8_t buf[512];
  for (;;) {
    if (is_canceled(k->job)) {
      k->err = ECANCELED;
      return false;
    }
    int64_t left = deadline - brj_now_ms();
    if (left <= 0) {
      k->err = ETIMEDOUT;
      return false;
    }
    struct pollfd p = {k->fd, POLLIN, 0};
    int r = poll(&p, 1, left < 250 ? (int)left : 250);
    if (r == 0 || (r < 0 && errno == EINTR))
      continue;
    if (r < 0) {
      k->err = errno;
      return false;
    }
    ssize_t n = recv(k->fd, buf, sizeof buf, 0);
    if (n == 0)
      return true;
    if (n < 0 && (errno == EINTR || errno == EAGAIN))
      continue;
    if (n < 0) {
      k->err = errno;
      return false;
    }
  }
}

static send_result_t send_job(brj_hbp_job_t *j, sink_t *k,
                              const uint8_t *back, size_t back_len) {
  int sfd = fileno(j->spool);
  uint8_t *chunk = malloc(CHUNK);
  if (!chunk) {
    k->err = ENOMEM;
    return SEND_SPOOL;
  }
  send_result_t r = SEND_OK;
  if (!brj_hbp_write_prologue(sink_write, k)) {
    r = write_failed(k);
    goto out;
  }
  for (int c = 0; c < j->copies; c++) {
    for (off_t off = 0;;) {
      ssize_t n = pread(sfd, chunk, CHUNK, off);
      if (n < 0 && errno == EINTR)
        continue;
      if (n < 0) {
        k->err = errno;
        r = SEND_SPOOL;
        goto out;
      }
      if (n == 0)
        break;
      off += n;
      if (is_canceled(j)) {
        r = SEND_CANCELED;
        goto out;
      }
      if (!sink_write(k, chunk, (size_t)n)) {
        r = write_failed(k);
        goto out;
      }
    }
    if (back_len && !sink_write(k, back, back_len)) {
      r = write_failed(k);
      goto out;
    }
  }
  if (!brj_hbp_write_epilogue(sink_write, k))
    r = write_failed(k);
  else if (k->socket && !drain(k))
    r = SEND_UNCONFIRMED;
out:
  free(chunk);
  return r;
}

// Checks the job is complete and builds the blank back page an odd-page
// duplex copy needs. false: errbuf is set and j is freed.
static bool prepare_send(brj_hbp_job_t *j, membuf_t *back, char *errbuf,
                         size_t errlen) {
  errbuf[0] = '\0';
  if (!j) {
    snprintf(errbuf, errlen, "no job");
    return false;
  }
  if (j->in_page)
    set_err(j, "page %u was not ended", j->pages + 1);
  else if (j->pages == 0)
    set_err(j, "job has no pages");
  if (!j->failed && fflush(j->spool) != 0)
    set_err(j, "cannot write the spool file: %s", strerror(errno));

  // A copy of an odd-page duplex job ends on a blank back.
  if (!j->failed && j->s.duplex != BRJ_DUPLEX_NONE && j->pages % 2) {
    brj_hbp_writer_t *bw = brj_hbp_writer_new(&j->s, mem_write, back);
    if (!bw || !brj_hbp_writer_page_begin(bw, 2, false) ||
        !brj_hbp_writer_page_end(bw))
      set_err(j, "out of memory for the blank back page");
    brj_hbp_writer_free(bw);
  }
  if (j->failed) {
    snprintf(errbuf, errlen, "%s", j->err);
    free(back->d);
    back->d = NULL;
    destroy(j);
    return false;
  }
  return true;
}

static void report_send(send_result_t r, const sink_t *k, char *errbuf,
                        size_t errlen) {
  if (r == SEND_LOST)
    snprintf(errbuf, errlen,
             "connection lost after %zu bytes; check the printout "
             "(not retried): %s",
             k->sent, strerror(k->err));
  else if (r == SEND_CANCELED && k->socket)
    snprintf(errbuf, errlen,
             "canceled during transfer; check the printer for partial output "
             "before resubmitting");
  else if (r == SEND_SPOOL)
    snprintf(errbuf, errlen, "cannot read the spool file after %zu bytes: %s",
             k->sent, strerror(k->err));
  else if (r == SEND_UNCONFIRMED)
    snprintf(errbuf, errlen,
             "all %zu bytes were written, but delivery is unconfirmed; "
             "check the printout (not retried): %s",
             k->sent, strerror(k->err));
}

bool brj_hbp_finish(brj_hbp_job_t *j, char *errbuf, size_t errlen) {
  char dummy[1];
  if (!errbuf || errlen == 0) {
    errbuf = dummy;
    errlen = sizeof dummy;
  }
  membuf_t back = {0};
  if (!prepare_send(j, &back, errbuf, errlen))
    return false;

  bool ok = false;
  char err[192] = "";
  int attempt;
  for (attempt = 1; attempt <= j->max_attempts; attempt++) {
    int fd = brj_net_connect_cancelable(j->host, j->port, j->connect_timeout_ms,
                                        j->canceled, j->cancel_ctx);
    if (fd < 0) {
      if (errno == ECANCELED) {
        ok = true;
        break;
      }
      snprintf(err, sizeof err, "cannot connect to %s:%d: %s", j->host,
               j->port, strerror(errno));
      if (attempt < j->max_attempts) {
        if (brj_sleep_cancelable(j->retry_delay_ms, j->canceled, j->cancel_ctx)) {
          ok = true;
          break;
        }
      }
      continue;
    }
    // Connected: whatever happens now is final, a retry could reprint.
    sink_t k = {fd, j->io_timeout_ms, 0, 0, true, j};
    send_result_t r = send_job(j, &k, back.d, back.n);
    close(fd);
    ok = r == SEND_OK || r == SEND_CANCELED;
    report_send(r, &k, errbuf, errlen);
    break;
  }
  if (!ok && attempt > j->max_attempts)
    snprintf(errbuf, errlen, "job not printed after %d attempts: %s",
             j->max_attempts, err);
  free(back.d);
  destroy(j);
  return ok;
}

void brj_hbp_abort(brj_hbp_job_t *j) { destroy(j); }

bool brj_hbp_finish_to_fd(brj_hbp_job_t *j, int fd, char *errbuf,
                          size_t errlen) {
  char dummy[1];
  if (!errbuf || errlen == 0) {
    errbuf = dummy;
    errlen = sizeof dummy;
  }
  membuf_t back = {0};
  if (!prepare_send(j, &back, errbuf, errlen))
    return false;
  sink_t k = {fd, j->io_timeout_ms, 0, 0, false, j};
  send_result_t r = send_job(j, &k, back.d, back.n);
  if (r == SEND_LOST)
    snprintf(errbuf, errlen, "write failed after %zu bytes: %s", k.sent,
             strerror(k.err));
  else
    report_send(r, &k, errbuf, errlen);
  free(back.d);
  destroy(j);
  return r == SEND_OK || r == SEND_CANCELED;
}
