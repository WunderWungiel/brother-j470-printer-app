// SPDX-License-Identifier: GPL-3.0-or-later
// One scan session (scan.md §6). Mirrors brscan4's dialogue: a Q connection,
// then I, D ADF (glass only) and X on a second one. Differs where the device
// silently does the wrong thing: a loaded feeder when the glass was asked, an
// empty feeder when the feeder was asked.
#define _POSIX_C_SOURCE 200809L
#include "scan.h"
#include "util.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "net.h"

#define BUF_CAP (192 * 1024) // > one 65536-byte chunk, >= 128 KiB
#define GREETING_MAX 64
#define CANCEL_DRAIN_MS 2000 // wait for the 0x83 ack after ESC R

void brj_scan_request_default(brj_scan_request_t *rq) {
  *rq = (brj_scan_request_t){BRJ_SCAN_SRC_AUTO, BRJ_SCAN_COLOR, 300, 50, 50, {0, 0, 0, 0}};
}

void brj_scan_opts_default(brj_scan_opts_t *o) {
  *o = (brj_scan_opts_t){
    .port = BRJ_SCAN_PORT,
    .connect_timeout_ms = 5000,
    .reply_timeout_ms = 10000,
    .data_timeout_ms = 60000,
  };
}

const char *brj_scan_result_str(brj_scan_result_t r) {
  switch (r) {
  case BRJ_SCAN_OK: return "ok";
  case BRJ_SCAN_ERR_INVALID: return "invalid request";
  case BRJ_SCAN_ERR_CONNECT: return "cannot connect";
  case BRJ_SCAN_ERR_BUSY: return "scanner busy";
  case BRJ_SCAN_ERR_FEEDER_EMPTY: return "document feeder empty";
  case BRJ_SCAN_ERR_FEEDER_LOADED: return "document feeder loaded";
  case BRJ_SCAN_ERR_PROTOCOL: return "protocol error";
  case BRJ_SCAN_ERR_DEVICE: return "device error";
  case BRJ_SCAN_ERR_IO: return "connection lost";
  case BRJ_SCAN_ERR_TIMEOUT: return "timed out";
  case BRJ_SCAN_ERR_CANCELED: return "canceled";
  case BRJ_SCAN_ERR_SINK: return "page output failed";
  }
  return "unknown error";
}

// One connection with its receive buffer.
typedef struct {
  int fd;
  uint8_t *buf;
  size_t len;
  const brj_scan_opts_t *o;
  char *err;
  size_t errlen;
} conn_t;

static brj_scan_result_t fail(conn_t *c, brj_scan_result_t r, const char *fmt, ...)
    __attribute__((format(printf, 3, 4)));

static brj_scan_result_t fail(conn_t *c, brj_scan_result_t r, const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(c->err, c->errlen, fmt, ap);
  va_end(ap);
  return r;
}

// Reads more bytes into c->buf, waiting up to timeout_ms. OK, or the error
// (err set) for a timeout, a cancel, EOF or a socket error.
static brj_scan_result_t fill(conn_t *c, int timeout_ms, const char *what) {
  if (c->len == BUF_CAP)
    return fail(c, BRJ_SCAN_ERR_PROTOCOL, "%s: reply too long", what);
  if (timeout_ms < 0)
    timeout_ms = 0;
  ssize_t n = brj_net_read_some(c->fd, c->buf + c->len, BUF_CAP - c->len, timeout_ms,
                                c->o->canceled, c->o->cancel_ctx);
  if (n > 0) {
    c->len += (size_t)n;
    return BRJ_SCAN_OK;
  }
  if (n == 0)
    return fail(c, BRJ_SCAN_ERR_IO, "%s: the scanner closed the connection", what);
  if (errno == ETIMEDOUT)
    return fail(c, BRJ_SCAN_ERR_TIMEOUT, "%s: no answer from the scanner", what);
  if (errno == ECANCELED)
    return fail(c, BRJ_SCAN_ERR_CANCELED, "canceled");
  return fail(c, BRJ_SCAN_ERR_IO, "%s: %s", what, strerror(errno));
}

static void consume(conn_t *c, size_t n) {
  memmove(c->buf, c->buf + n, c->len - n);
  c->len -= n;
}

static brj_scan_result_t send_req(conn_t *c, const uint8_t *req, size_t n, const char *what) {
  if (n == 0)
    return fail(c, BRJ_SCAN_ERR_INVALID, "%s: request too long", what);
  if (brj_net_write_all(c->fd, req, n, c->o->reply_timeout_ms, c->o->canceled,
                        c->o->cancel_ctx))
    return BRJ_SCAN_OK;
  if (errno == ECANCELED)
    return fail(c, BRJ_SCAN_ERR_CANCELED, "canceled");
  if (errno == ETIMEDOUT)
    return fail(c, BRJ_SCAN_ERR_TIMEOUT, "%s: the scanner does not take data", what);
  return fail(c, BRJ_SCAN_ERR_IO, "%s: %s", what, strerror(errno));
}

// Connects and reads the greeting line (scan.md §6, §7).
static brj_scan_result_t open_conn(conn_t *c, const char *host) {
  c->len = 0;
  c->fd = brj_net_connect_cancelable(host, c->o->port, c->o->connect_timeout_ms,
                                     c->o->canceled, c->o->cancel_ctx);
  if (c->fd < 0) {
    int error = errno;
    if (error == ECANCELED)
      return fail(c, BRJ_SCAN_ERR_CANCELED, "canceled");
    brj_scan_result_t result = error == ETIMEDOUT ? BRJ_SCAN_ERR_TIMEOUT
                                                  : BRJ_SCAN_ERR_CONNECT;
    return fail(c, result, "cannot connect to %s port %d: %s", host, c->o->port,
                strerror(error));
  }
  long long deadline = brj_now_ms() + c->o->reply_timeout_ms;
  uint8_t *lf;
  while (!(lf = memchr(c->buf, '\n', c->len))) {
    if (c->len >= GREETING_MAX)
      return fail(c, BRJ_SCAN_ERR_PROTOCOL, "greeting longer than %d bytes", GREETING_MAX);
    brj_scan_result_t r = fill(c, (int)(deadline - brj_now_ms()), "greeting");
    if (r != BRJ_SCAN_OK)
      return r;
  }
  size_t n = (size_t)(lf - c->buf);
  char line[GREETING_MAX + 1];
  if (n > GREETING_MAX)
    n = GREETING_MAX;
  memcpy(line, c->buf, n);
  line[n] = '\0';
  if (n > 0 && line[n - 1] == '\r')
    line[n - 1] = '\0';
  consume(c, (size_t)(lf - c->buf) + 1);
  switch (brj_scan_parse_greeting(line)) {
  case BRJ_GREETING_READY: return BRJ_SCAN_OK;
  case BRJ_GREETING_BUSY:
    return fail(c, BRJ_SCAN_ERR_BUSY,
                "scanner busy (another scan, a copy or another host is using it)");
  default: break;
  }
  for (char *p = line; *p; p++)
    if (*p < 0x20 || *p > 0x7e)
      *p = '?';
  return fail(c, BRJ_SCAN_ERR_PROTOCOL, "unexpected greeting \"%s\"", line);
}

static void close_conn(conn_t *c) {
  if (c->fd >= 0)
    close(c->fd);
  c->fd = -1;
}

// After ESC R the device finishes the chunk in flight and sends 0x83
// (scan.md §6). Waits for it briefly, so the close does not cut the cancel.
static void cancel_scan(conn_t *c) {
  static const uint8_t esc_r[] = {0x1b, 'R'};
  if (!brj_net_write_all(c->fd, esc_r, sizeof esc_r, CANCEL_DRAIN_MS, NULL, NULL))
    return;
  long long deadline = brj_now_ms() + CANCEL_DRAIN_MS;
  for (;;) {
    brj_scan_chunk_t ch;
    brj_scan_next_chunk(c->buf, c->len, &ch);
    if (ch.kind == BRJ_CHUNK_NEED_MORE) {
      long long left = deadline - brj_now_ms();
      if (left <= 0 || c->len == BUF_CAP)
        return;
      ssize_t n = brj_net_read_some(c->fd, c->buf + c->len, BUF_CAP - c->len, (int)left,
                                    NULL, NULL);
      if (n <= 0)
        return;
      c->len += (size_t)n;
      continue;
    }
    if (ch.kind == BRJ_CHUNK_SESSION_END || (ch.kind == BRJ_CHUNK_UNKNOWN && ch.id == 0x83))
      return;
    consume(c, ch.consumed);
  }
}

static bool is_canceled(const brj_scan_opts_t *o) { return o->canceled && o->canceled(o->cancel_ctx); }

// True if the buffered data already holds the session's 0x80, so a failed
// page must not send ESC R after the device has finished.
static bool buffered_session_end(const conn_t *c) {
  size_t off = 0;
  for (;;) {
    brj_scan_chunk_t ch;
    brj_scan_next_chunk(c->buf + off, c->len - off, &ch);
    if (ch.kind == BRJ_CHUNK_SESSION_END)
      return true;
    if (ch.kind == BRJ_CHUNK_NEED_MORE || ch.kind == BRJ_CHUNK_UNKNOWN ||
        ch.consumed == 0 || ch.consumed > c->len - off)
      return false;
    off += ch.consumed;
  }
}

// Rule 7: X sent; chunks until 0x80.
static brj_scan_result_t receive(conn_t *c, const brj_scan_request_t *rq,
                                 const brj_scan_layout_t *l, const uint8_t *tone, bool from_adf,
                                 brj_scan_page_fn on_page, void *ctx) {
  brj_scan_page_t *pg = NULL;
  brj_scan_result_t r = BRJ_SCAN_OK;
  unsigned delivered = 0;
  for (;;) {
    if (is_canceled(c->o)) {
      r = fail(c, BRJ_SCAN_ERR_CANCELED, "canceled");
      break;
    }
    brj_scan_chunk_t ch;
    brj_scan_next_chunk(c->buf, c->len, &ch);
    if (ch.kind == BRJ_CHUNK_NEED_MORE) {
      r = fill(c, c->o->data_timeout_ms, "image data");
      if (r != BRJ_SCAN_OK)
        break;
      continue;
    }
    if (ch.kind == BRJ_CHUNK_SESSION_END) {
      if (pg)
        r = fail(c, BRJ_SCAN_ERR_PROTOCOL, "page %u has no end mark", pg->number);
      else if (delivered == 0)
        r = fail(c, BRJ_SCAN_ERR_DEVICE, "the scanner ended the scan with no pages");
      break;
    }
    // After WIA's source request the lease always names the feeder, so an empty
    // one shows only here (scan.md §9).
    if (ch.kind == BRJ_CHUNK_UNKNOWN && ch.id == 0xc2 && from_adf && !pg && delivered == 0) {
      r = fail(c, BRJ_SCAN_ERR_FEEDER_EMPTY, "the document feeder is empty");
      break;
    }
    if (ch.kind == BRJ_CHUNK_UNKNOWN) {
      r = fail(c, BRJ_SCAN_ERR_DEVICE, "device reported status 0x%02x", ch.id);
      break;
    }
    if (!pg) {
      pg = brj_scan_page_new_layout(ch.page, rq->mode, rq->dpi, l, tone, from_adf);
      if (!pg) {
        r = fail(c, BRJ_SCAN_ERR_IO, "out of memory");
        break;
      }
    }
    if (ch.kind == BRJ_CHUNK_PAGE_END) {
      if (ch.page != pg->number) {
        r = fail(c, BRJ_SCAN_ERR_PROTOCOL, "page %u ended inside page %u", ch.page,
                 pg->number);
        break;
      }
      if (!brj_scan_page_finish(pg)) {
        r = fail(c, BRJ_SCAN_ERR_PROTOCOL,
                 "page %u: incomplete or invalid image data", pg->number);
        brj_scan_page_free(pg);
        pg = NULL;
        consume(c, ch.consumed);
        // More pages or data may follow; abort and drain as for a cancel.
        // If the buffered session already ended, no request is needed.
        if (!buffered_session_end(c))
          cancel_scan(c);
        break;
      }
      bool ok = on_page(ctx, pg);
      delivered++;
      brj_scan_page_free(pg);
      pg = NULL;
      if (!ok) {
        r = fail(c, BRJ_SCAN_ERR_SINK, "page output failed");
        break;
      }
    } else if (!brj_scan_page_add(pg, &ch)) {
      r = fail(c, BRJ_SCAN_ERR_PROTOCOL,
               "page %u: unexpected data (chunk 0x%02x for page %u, or more than asked for)",
               pg->number, ch.id, ch.page);
      break;
    }
    consume(c, ch.consumed);
  }
  brj_scan_page_free(pg); // a page in progress is never delivered
  if (r == BRJ_SCAN_ERR_CANCELED || r == BRJ_SCAN_ERR_SINK)
    cancel_scan(c);
  return r;
}

// One status byte, the reply to a source request or feeder probe.
static brj_scan_result_t read_status(conn_t *c, const char *what, uint8_t *status) {
  brj_scan_result_t r;
  long long deadline = brj_now_ms() + c->o->reply_timeout_ms;
  while (c->len < 1)
    if ((r = fill(c, (int)(deadline - brj_now_ms()), what)) != BRJ_SCAN_OK)
      return r;
  *status = c->buf[0];
  consume(c, 1);
  return BRJ_SCAN_OK;
}

// Greeting, the source request if `source` is not AUTO, and the lease.
static brj_scan_result_t open_lease(conn_t *c, const char *host, brj_scan_profile_t profile,
                                    brj_scan_source_t source, int dpi, brj_scan_mode_t mode,
                                    brj_scan_lease_t *lease) {
  uint8_t req[256];
  brj_scan_result_t r;
  size_t n;
  if ((r = open_conn(c, host)) != BRJ_SCAN_OK)
    return r;
  if (source != BRJ_SCAN_SRC_AUTO) {
    uint8_t status; // the driver goes on whatever it says (scan.md §9)
    n = brj_scan_req_select(req, sizeof req, source == BRJ_SCAN_SRC_ADF);
    if ((r = send_req(c, req, n, "source")) != BRJ_SCAN_OK ||
        (r = read_status(c, "source", &status)) != BRJ_SCAN_OK)
      return r;
  }
  n = brj_scan_req_lease_for(req, sizeof req, profile, dpi, mode);
  if ((r = send_req(c, req, n, "lease")) != BRJ_SCAN_OK)
    return r;
  long long deadline = brj_now_ms() + c->o->reply_timeout_ms;
  int l;
  while ((l = brj_scan_parse_lease(c->buf, c->len, lease)) == 0)
    if ((r = fill(c, (int)(deadline - brj_now_ms()), "lease")) != BRJ_SCAN_OK)
      return r;
  if (l < 0)
    return fail(c, BRJ_SCAN_ERR_PROTOCOL, "malformed lease reply");
  consume(c, (size_t)l);
  if (lease->status != 0)
    return fail(c, BRJ_SCAN_ERR_DEVICE, "device refused the scan (lease status %d)",
                lease->status);
  return BRJ_SCAN_OK;
}

static brj_scan_result_t query(conn_t *c, const char *host) {
  uint8_t req[16];
  brj_scan_result_t r;
  if ((r = open_conn(c, host)) != BRJ_SCAN_OK)
    return r;
  if ((r = send_req(c, req, brj_scan_req_query(req, sizeof req), "query")) != BRJ_SCAN_OK)
    return r;
  long long deadline = brj_now_ms() + c->o->reply_timeout_ms;
  int q;
  while ((q = brj_scan_parse_query_reply(c->buf, c->len)) == 0)
    if ((r = fill(c, (int)(deadline - brj_now_ms()), "query")) != BRJ_SCAN_OK)
      return r;
  if (q < 0)
    return fail(c, BRJ_SCAN_ERR_PROTOCOL, "unexpected query reply 0x%02x", c->buf[0]);
  close_conn(c);
  return BRJ_SCAN_OK;
}

static brj_scan_result_t session(conn_t *c, const brj_model_t *m, const char *host,
                                 const brj_scan_request_t *rq, brj_scan_page_fn on_page,
                                 void *ctx) {
  const brj_scan_caps_t *caps = m->scan;
  const brj_scan_profile_t profile = caps->profile;
  uint8_t req[256];
  brj_scan_result_t r;
  brj_scan_lease_t lease;
  brj_scan_source_t select = BRJ_SCAN_SRC_AUTO; // no source request

  // 2. Connection 1: capability query (kept to mirror brscan4).
  if (profile == BRJ_SCAN_PROFILE_COMPAT && (r = query(c, host)) != BRJ_SCAN_OK)
    return r;
  // The WIA dialogue names its source first. Windows' apps always choose one;
  // for AUTO, look at the feeder on a connection of its own.
  if (profile == BRJ_SCAN_PROFILE_WIA) {
    select = rq->source;
    if (select == BRJ_SCAN_SRC_AUTO) {
      if ((r = open_lease(c, host, profile, select, rq->dpi, rq->mode, &lease)) != BRJ_SCAN_OK)
        return r;
      close_conn(c);
      select = lease.adf == 1 ? BRJ_SCAN_SRC_ADF : BRJ_SCAN_SRC_FLATBED;
    }
  }

  // 3. Connection 2 (Windows: the only one): lease.
  if ((r = open_lease(c, host, profile, select, rq->dpi, rq->mode, &lease)) != BRJ_SCAN_OK)
    return r;
  if (lease.xdpi != rq->dpi || lease.ydpi != rq->dpi)
    return fail(c, BRJ_SCAN_ERR_DEVICE, "device offered %dx%d dpi, not %d", lease.xdpi,
                lease.ydpi, rq->dpi);

  // 4. Source check (scan.md §6).
  bool from_adf;
  switch (select == BRJ_SCAN_SRC_AUTO ? rq->source : select) {
  case BRJ_SCAN_SRC_FLATBED:
    if (lease.adf == 1)
      return fail(c, BRJ_SCAN_ERR_FEEDER_LOADED,
                  "paper is in the document feeder; remove it to scan from the glass");
    from_adf = false;
    break;
  case BRJ_SCAN_SRC_ADF:
    if (lease.adf != 1)
      return fail(c, BRJ_SCAN_ERR_FEEDER_EMPTY, "the document feeder is empty");
    from_adf = true;
    break;
  default: from_adf = lease.adf == 1; break;
  }

  // The feeder moves a sub-area by a rule not yet derived (scan.md §5,
  // fb-adf-loaded): refuse it rather than scan the wrong region.
  if (profile == BRJ_SCAN_PROFILE_COMPAT && from_adf && (rq->area.w || rq->area.h || rq->area.x || rq->area.y))
    return fail(c, BRJ_SCAN_ERR_INVALID,
                "a scan area works only on the glass, not with the document feeder");

  // 5. ADF probe, as brscan4 sends it for the glass.
  if (profile == BRJ_SCAN_PROFILE_COMPAT && !from_adf) {
    if ((r = send_req(c, req, brj_scan_req_adf_probe(req, sizeof req), "feeder probe")) !=
        BRJ_SCAN_OK)
      return r;
    uint8_t d;
    if ((r = read_status(c, "feeder probe", &d)) != BRJ_SCAN_OK)
      return r;
    if (d != 0xc2)
      return fail(c, BRJ_SCAN_ERR_FEEDER_LOADED,
                  "paper is in the document feeder; remove it to scan from the glass");
  }

  // 6. Area.
  if (profile == BRJ_SCAN_PROFILE_COMPAT &&
      brj_scan_max_height_px(caps, rq->dpi, from_adf, lease.height_px) < 1)
    return fail(c, BRJ_SCAN_ERR_DEVICE, "the scanner reported no scan height (lease %d px)",
                lease.height_px);
  brj_scan_layout_t l;
  if (!brj_scan_layout(caps, rq->dpi, rq->mode, &rq->area, from_adf, lease.width_px,
                       lease.height_px, &l, c->err, c->errlen))
    return BRJ_SCAN_ERR_INVALID;
  if (!brj_scan_layout_valid(&l, rq->mode))
    return fail(c, BRJ_SCAN_ERR_INVALID, "this scan area can't be laid out on a page");

  // 7. Scan.
  size_t n = brj_scan_req_start_for(req, sizeof req, profile, rq->dpi, rq->mode, rq->brightness,
                                    rq->contrast, &l.a, from_adf);
  uint8_t table[256];
  const uint8_t *tone =
    brj_scan_tone_table(profile, rq->mode, rq->brightness, rq->contrast, table) ? table : NULL;
  if (c->o->canceled && c->o->canceled(c->o->cancel_ctx))
    return fail(c, BRJ_SCAN_ERR_CANCELED, "canceled");
  if (c->o->on_started) {
    c->o->on_started(c->o->started_ctx, from_adf);
    if (c->o->canceled && c->o->canceled(c->o->cancel_ctx))
      return fail(c, BRJ_SCAN_ERR_CANCELED, "canceled");
  }
  if ((r = send_req(c, req, n, "start")) != BRJ_SCAN_OK)
    return r;
  return receive(c, rq, &l, tone, from_adf, on_page, ctx);
}

bool brj_scan_request_check(const brj_model_t *m, const brj_scan_request_t *rq, char *err,
                            size_t errlen) {
  const char *why = NULL;
  if (!m->scan || !brj_scan_caps_has_dpi(m->scan, rq->dpi)) {
    snprintf(err, errlen, "%d dpi is not a scan resolution of this model", rq->dpi);
    return false;
  }
  if (rq->brightness < 0 || rq->brightness > 100 || rq->contrast < 0 || rq->contrast > 100)
    why = "brightness and contrast must be 0..100";
  else if (rq->mode != BRJ_SCAN_COLOR && rq->mode != BRJ_SCAN_GRAY &&
           rq->mode != BRJ_SCAN_LINEART)
    why = "unknown scan mode";
  else if (rq->source != BRJ_SCAN_SRC_AUTO && rq->source != BRJ_SCAN_SRC_FLATBED &&
           rq->source != BRJ_SCAN_SRC_ADF)
    why = "unknown scan source";
  if (why) {
    snprintf(err, errlen, "%s", why);
    return false;
  }
  // The area's shape (negative, zero width or height, past the right edge).
  if (m->scan->profile != BRJ_SCAN_PROFILE_COMPAT) {
    brj_scan_layout_t l;
    int lease_w = m->scan->win.area_width * rq->dpi / 1000;
    return brj_scan_layout(m->scan, rq->dpi, rq->mode, &rq->area,
                           rq->source != BRJ_SCAN_SRC_FLATBED, lease_w, 0, &l, err, errlen);
  }
  // The bottom edge needs the lease and is checked in the session.
  brj_scan_px_area_t px;
  return brj_scan_area_to_px(m->scan, rq->dpi, &rq->area, 1 << 20, &px, err, errlen);
}

brj_scan_result_t brj_scan_run(const brj_model_t *m, const char *host, const brj_scan_opts_t *o,
                               const brj_scan_request_t *rq, brj_scan_page_fn on_page, void *ctx,
                               char *err, size_t errlen) {
  conn_t c = {.fd = -1, .o = o, .err = err, .errlen = errlen};
  if (errlen)
    err[0] = '\0';

  // 1. Validate.
  if (!brj_scan_request_check(m, rq, err, errlen))
    return BRJ_SCAN_ERR_INVALID;

  c.buf = malloc(BUF_CAP);
  if (!c.buf)
    return fail(&c, BRJ_SCAN_ERR_IO, "out of memory");
  brj_scan_result_t r = session(&c, m, host, rq, on_page, ctx);
  close_conn(&c);
  free(c.buf);
  return r;
}

brj_scan_result_t brj_scan_probe(const brj_model_t *m, const char *host,
                                 const brj_scan_opts_t *o, bool *adf_loaded,
                                 char *err, size_t errlen) {
  conn_t c = {.fd = -1, .o = o, .err = err, .errlen = errlen};
  if (errlen)
    err[0] = '\0';
  if (!m->scan || !brj_scan_caps_has_dpi(m->scan, 300))
    return fail(&c, BRJ_SCAN_ERR_DEVICE, "this model has no 300 dpi scan mode");
  c.buf = malloc(BUF_CAP);
  if (!c.buf)
    return fail(&c, BRJ_SCAN_ERR_IO, "out of memory");
  brj_scan_lease_t lease;
  brj_scan_result_t r = open_lease(&c, host, m->scan->profile, BRJ_SCAN_SRC_AUTO, 300,
                                   BRJ_SCAN_COLOR, &lease);
  close_conn(&c);
  free(c.buf);
  if (r == BRJ_SCAN_OK)
    *adf_loaded = lease.adf == 1;
  return r;
}
