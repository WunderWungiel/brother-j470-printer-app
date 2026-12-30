// SPDX-License-Identifier: GPL-3.0-or-later
// Native HBP job (tests/test_hbp_job.c): plain (plain paper by Brother's method) or
// colour -> halftone (everything else) -> writer into a
// spool file of page sections; finish() frames them with the job prologue
// and epilogue and sends them to the raw port.
#define _POSIX_C_SOURCE 200809L
#include "hbp_job.h"
#include "color.h"
#include "halftone.h"
#include "hbp_jpeg.h"
#include "hbp_writer.h"
#include "dots.h"
#include "enlarge.h"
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

// A page of the job: its section of the spool file, or that of an earlier page.
typedef struct {
  brj_hbp_page_info_t part;
  off_t off;
  uint64_t hash; // of its raster, with cfg.reuse_pages only
  bool inked;
} job_page_t;

struct brj_hbp_job_s {
  char *host;
  int port, max_attempts, retry_delay_ms, connect_timeout_ms, io_timeout_ms;
  int close_timeout_ms;
  bool (*canceled)(void *ctx);
  void *cancel_ctx;
  brj_hbp_settings_t s; // the writer points here
  int copies;
  bool collate;

  char spool_path[PATH_MAX];
  FILE *spool;
  brj_hbp_writer_t *w;
  brj_dots_t *dots;   // s.exact; then color, ht, pk and rot stay unused
  job_page_t *page_list;
  unsigned pages, pages_cap;
  off_t spooled, page_start; // bytes written; where the page's section starts
  bool reuse_pages;

  // Current page.
  bool in_page, turned, inked;
  int side;            // 0: one-sided, 1: front, 2: back
  uint64_t hash;
  cups_page_header2_t hdr;
  unsigned channels, next_y;
  brj_page_t *page;    // s.exact: the whole page
  brj_color_t *color;
  brj_enlarge_t *enlarge; // borderless pages of the paper's size, else NULL
  brj_halftone_t *ht[4];
  unsigned np;
  size_t rb;           // packed bytes per plane row
  uint8_t *pk[4];      // packed rows of the current device row
  uint8_t *white;      // one white input line (for skipped lines)
  uint8_t **rot;       // turned: dev_rows * np packed rows, NULL = blank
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
  brj_page_free(j->page);
  j->page = NULL;
  brj_color_free(j->color);
  j->color = NULL;
  brj_enlarge_free(j->enlarge);
  j->enlarge = NULL;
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
  brj_dots_free(j->dots);
  brj_hbp_writer_free(j->w);
  free(j->page_list);
  if (j->spool)
    fclose(j->spool);
  if (j->spool_path[0])
    unlink(j->spool_path);
  free(j->host);
  free(j);
}

static bool spool_write(void *ctx, const void *buf, size_t len) {
  brj_hbp_job_t *j = ctx;
  j->spooled += (off_t)len;
  return fwrite(buf, 1, len, j->spool) == len;
}

brj_hbp_job_t *brj_hbp_begin(const brj_hbp_cfg_t *cfg,
                             const brj_hbp_settings_t *s, int copies,
                             bool collate) {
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
  j->reuse_pages = cfg->reuse_pages;
  j->s = *s;
  j->copies = copies > 0 ? copies : 1;
  j->collate = collate;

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
  if (s->exact && !s->jpeg)
    j->dots = brj_dots_new(s, cfg->head);
  if (!j->w || (s->exact && !s->jpeg && !j->dots)) {
    destroy(j);
    return NULL;
  }
  return j;
}

// FNV-1a over words, with the high bits folded back in.
static uint64_t hash_bytes(uint64_t h, const void *buf, size_t len) {
  const uint8_t *p = buf;
  h ^= 0xcbf29ce484222325u;
  for (; len; p += 8) {
    uint64_t v = 0;
    size_t n = len < 8 ? len : 8;
    memcpy(&v, p, n);
    len -= n;
    h = (h ^ v) * 0x100000001b3u;
    h ^= h >> 29;
  }
  return h;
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
  j->rb = s->row_bytes;

  // Duplex: odd pages are fronts. Long-edge backs are turned 180°.
  j->side = s->duplex == BRJ_DUPLEX_NONE ? 0 : (int)(j->pages % 2 + 1);
  j->turned = s->duplex == BRJ_DUPLEX_LONG && j->side == 2;
  j->inked = false;
  const unsigned about[] = {(unsigned)j->side, dpi, ch, hdr->cupsWidth, hdr->cupsHeight};
  j->hash = hash_bytes(0, about, sizeof about);

  j->white = malloc(hdr->cupsBytesPerLine);
  unsigned width = hdr->cupsWidth, height = hdr->cupsHeight;
  bool enlarged = brj_hbp_enlarged(&s->layout, hdr->cupsWidth, hdr->cupsHeight, dpi,
                                   &width, &height);
  if (enlarged)
    j->enlarge = brj_enlarge_new(hdr->cupsWidth, hdr->cupsHeight, width, height, ch);
  if (s->exact)
    j->page = brj_page_new(width, height, dpi, ch);
  else
    j->color = brj_color_new(s, width, height, dpi, ch);
  bool ok = (j->page || j->color) && j->white && (j->enlarge || !enlarged);
  if (ok && j->page) {
    int x, y;
    unsigned scale = 600 / dpi;
    brj_hbp_area_origin(&s->layout, width * scale, height * scale, 600, &x, &y);
    brj_page_area(j->page, x * (int)s->src_dpi / 600, y * (int)s->src_dpi / 600,
                  s->src_dpi, s->src_width, s->src_height);
  }
  for (unsigned i = 0; i < j->np && ok && j->color; i++) {
    j->ht[i] = brj_halftone_new(s->width_px, s->levels, s->bits);
    j->pk[i] = calloc(1, j->rb);
    ok = j->ht[i] && j->pk[i];
  }

  // A kernel turns the page itself; here it takes a page of device rows.
  j->dev_rows = s->src_height * s->y_dpi / s->src_dpi;
  if (ok && j->turned && j->color) {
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
  j->page_start = j->spooled;
  // A whole page (j->page) may turn out to be a repeat: it starts at its end.
  if (!j->page && !brj_hbp_writer_page_begin(j->w, j->side, j->turned)) {
    page_free(j);
    set_err(j, "cannot write page %u to the spool file", page_number);
    return false;
  }
  return true;
}

void brj_hbp_page_landscape(brj_hbp_job_t *j) {
  if (!j || !j->in_page || !j->page)
    return; // only whole pages are enhanced
  brj_page_set_landscape(j->page);
  // The same raster without the turn can print differently: not a copy.
  j->hash = hash_bytes(j->hash, "turned", 6);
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
  if (!j->turned)
    return brj_hbp_writer_row(j->w, any ? planes : NULL, NULL);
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

static bool kernel_row(void *ctx, const uint8_t *const *planes,
                       const brj_ink_row_t *ink) {
  return brj_hbp_writer_row(((brj_hbp_job_t *)ctx)->w, planes, ink);
}

static unsigned next_nozzle(void *ctx) {
  return brj_hbp_writer_next_nozzle(((brj_hbp_job_t *)ctx)->w);
}

// One line of the page that gets printed.
static bool page_line(void *ctx, const uint8_t *line) {
  brj_hbp_job_t *j = ctx;
  return j->page ? brj_page_line(j->page, line)
                 : brj_color_line(j->color, line, emit_row, j);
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
    if (j->reuse_pages && j->page) {
      size_t len = (size_t)j->hdr.cupsWidth * j->channels;
      j->hash = hash_bytes(j->hash, l, len);
      j->inked = j->inked || memcmp(l, j->white, len) != 0;
    }
    if (j->enlarge ? !brj_enlarge_line(j->enlarge, l, page_line, j)
                   : !page_line(j, l)) {
      set_err(j, j->page ? "out of memory for page %u"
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
          reverse_pixels(j->pk[i], row[i], j->rb, (unsigned)(j->rb * 8 / j->s.bits),
                         j->s.bits);
          planes[i] = j->pk[i];
          any = true;
        }
    }
    if (!brj_hbp_writer_row(j->w, any ? planes : NULL, NULL))
      return false;
  }
  return true;
}

// Room for one more page in the list, zeroed. NULL: out of memory.
static job_page_t *new_page(brj_hbp_job_t *j) {
  if (j->pages == j->pages_cap) {
    unsigned cap = j->pages_cap ? 2 * j->pages_cap : 16;
    job_page_t *q = realloc(j->page_list, cap * sizeof *q);
    if (!q)
      return NULL;
    j->page_list = q;
    j->pages_cap = cap;
  }
  j->page_list[j->pages] = (job_page_t){0};
  return &j->page_list[j->pages];
}

// Adds the page as a copy of an earlier one with the same raster, if any.
static bool reuse_page(brj_hbp_job_t *j) {
  if (!j->reuse_pages || !j->inked || !j->page)
    return false;
  for (unsigned i = 0; i < j->pages; i++)
    if (j->page_list[i].inked && j->page_list[i].hash == j->hash) {
      job_page_t *pg = new_page(j);
      if (!pg)
        return false;
      *pg = j->page_list[i];
      j->pages++;
      return true;
    }
  return false;
}

// Writes the last of the page, which starts at `off` in the spool.
static bool finish_page(brj_hbp_job_t *j, off_t off) {
  job_page_t *pg = new_page(j);
  if (!pg)
    return false;
  pg->off = off;
  pg->hash = j->hash;
  pg->inked = j->inked;
  if (j->s.jpeg ? !brj_hbp_jpeg_page(&j->s, j->page, spool_write, j, &pg->part.len)
                : !brj_hbp_writer_page_end(j->w, &pg->part))
    return false;
  j->pages++;
  return true;
}

bool brj_hbp_end_page(brj_hbp_job_t *j) {
  if (!j || j->failed || !j->in_page)
    return false;
  if (reuse_page(j)) {
    page_free(j);
    return true;
  }
  errno = 0; // a failure without errno is an allocation or encoding one
  // Pages made row by row (j->color) began in the spool with their header.
  const off_t off = j->page ? j->spooled : j->page_start;
  const brj_kernel_out_t out = {kernel_row, next_nozzle, j};
  bool ok = j->s.jpeg ? true
            : j->page ? brj_hbp_writer_page_begin(j->w, j->side, j->turned) &&
                            brj_dots_page(j->dots, j->page, j->turned, &out)
                    : brj_color_flush(j->color, emit_row, j) &&
                          (!j->turned || emit_rotated(j));
  ok = ok && finish_page(j, off);
  int e = errno;
  page_free(j);
  if (!ok) {
    set_err(j, "cannot write page %u to the spool file: %s", j->pages + 1,
            e ? strerror(e) : "out of memory");
    return false;
  }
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

// The page printed at position i of the whole output, copies included.
static unsigned page_at(const brj_hbp_job_t *j, unsigned i) {
  if (j->collate)
    return i % j->pages;
  unsigned sheet = j->s.duplex == BRJ_DUPLEX_NONE ? 1 : 2, c = (unsigned)j->copies;
  return i / (sheet * c) * sheet + i % sheet;
}

// Copies [off, off + len) of the spool file.
static send_result_t send_part(brj_hbp_job_t *j, sink_t *k, uint8_t *chunk,
                               off_t off, size_t len) {
  while (len) {
    ssize_t n = pread(fileno(j->spool), chunk, len < CHUNK ? len : CHUNK, off);
    if (n < 0 && errno == EINTR)
      continue;
    if (n <= 0) {
      k->err = n ? errno : EIO;
      return SEND_SPOOL;
    }
    off += n;
    len -= (size_t)n;
    if (is_canceled(j))
      return SEND_CANCELED;
    if (!sink_write(k, chunk, (size_t)n))
      return write_failed(k);
  }
  return SEND_OK;
}

// Brother's driver sends `t` for these pages only (hbp.md, Page ends).
static bool has_release(const brj_hbp_settings_t *s) {
  const int A4 = 1, LETTER = 0;
  return s->duplex == BRJ_DUPLEX_NONE && !s->borderless &&
         (s->mode == BRJ_MODE_DRAFT || s->mode == BRJ_MODE_NORMAL) &&
         (s->layout.size_code == A4 || s->layout.size_code == LETTER);
}

// Whether the pages are `n` copies of a document, 1 2 1 2 or 1 1 2 2.
static bool is_copies(const brj_hbp_job_t *j, unsigned n) {
  const job_page_t *p = j->page_list;
  const unsigned doc = j->pages / n;
  bool whole = true, each = true, inked = false;
  for (unsigned i = 0; i < j->pages; i++) {
    whole = whole && p[i].hash == p[i % doc].hash;
    each = each && p[i].hash == p[i / n * n].hash;
    inked = inked || p[i].inked;
  }
  return inked && (whole || each);
}

// Whether the job prints copies, made here or sent as further pages.
static bool has_copies(const brj_hbp_job_t *j) {
  if (j->copies > 1)
    return true;
  for (unsigned n = 2; j->reuse_pages && j->s.exact && n <= j->pages; n++)
    if (j->pages % n == 0 && is_copies(j, n))
      return true;
  return false;
}

// How pages end depends on what follows them (hbp.md §7.0).
static send_result_t send_pages(brj_hbp_job_t *j, sink_t *k, uint8_t *chunk) {
  // JPEG pages carry their own end; they are never two-sided.
  const bool jpeg = j->s.jpeg, release = !jpeg && has_release(&j->s);
  const bool copies = release && has_copies(j);
  const unsigned total = j->pages * (unsigned)j->copies;
  for (unsigned i = 0; i < total; i++) {
    unsigned page = page_at(j, i);
    const brj_hbp_page_info_t *info = &j->page_list[page].part;
    off_t off = j->page_list[page].off;
    bool more = i + 1 < total;
    size_t head = release && more ? info->release : info->len;
    send_result_t r = send_part(j, k, chunk, off, head);
    if (r == SEND_OK && release && more) {
      if (!sink_write(k, "t", 1))
        return write_failed(k);
      r = send_part(j, k, chunk, off + (off_t)head, info->len - head);
    }
    if (r != SEND_OK)
      return r;
    // Windows loses the last copy's form feed where a `t` would touch it.
    bool lost = !more && copies && info->release == info->len;
    if (!jpeg && !lost && !sink_write(k, "\f", 1))
      return write_failed(k);
  }
  return SEND_OK;
}

static send_result_t send_job(brj_hbp_job_t *j, sink_t *k) {
  uint8_t *chunk = malloc(CHUNK);
  if (!chunk) {
    k->err = ENOMEM;
    return SEND_SPOOL;
  }
  send_result_t r = brj_hbp_write_prologue(sink_write, k, j->s.jpeg) ? send_pages(j, k, chunk)
                                                          : write_failed(k);
  if (r == SEND_OK && !brj_hbp_write_epilogue(sink_write, k))
    r = write_failed(k);
  else if (r == SEND_OK && k->socket && !drain(k))
    r = SEND_UNCONFIRMED;
  free(chunk);
  return r;
}

static bool blank_back(brj_hbp_job_t *j) {
  off_t off = j->spooled;
  j->inked = false;
  return brj_hbp_writer_page_begin(j->w, 2, j->s.duplex == BRJ_DUPLEX_LONG) &&
         finish_page(j, off);
}

// Checks the job is complete and adds the blank back page an odd-page duplex
// job needs. false: errbuf is set and j is freed.
static bool prepare_send(brj_hbp_job_t *j, char *errbuf, size_t errlen) {
  errbuf[0] = '\0';
  if (!j) {
    snprintf(errbuf, errlen, "no job");
    return false;
  }
  if (j->in_page)
    set_err(j, "page %u was not ended", j->pages + 1);
  else if (j->pages == 0)
    set_err(j, "job has no pages");
  if (!j->failed && j->s.duplex != BRJ_DUPLEX_NONE && j->pages % 2 &&
      !blank_back(j))
    set_err(j, "cannot write the blank back page to the spool file");
  if (!j->failed && fflush(j->spool) != 0)
    set_err(j, "cannot write the spool file: %s", strerror(errno));
  if (j->failed) {
    snprintf(errbuf, errlen, "%s", j->err);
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
  if (!prepare_send(j, errbuf, errlen))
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
    send_result_t r = send_job(j, &k);
    close(fd);
    ok = r == SEND_OK || r == SEND_CANCELED;
    report_send(r, &k, errbuf, errlen);
    break;
  }
  if (!ok && attempt > j->max_attempts)
    snprintf(errbuf, errlen, "job not printed after %d attempts: %s",
             j->max_attempts, err);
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
  if (!prepare_send(j, errbuf, errlen))
    return false;
  sink_t k = {fd, j->io_timeout_ms, 0, 0, false, j};
  send_result_t r = send_job(j, &k);
  if (r == SEND_LOST)
    snprintf(errbuf, errlen, "write failed after %zu bytes: %s", k.sent,
             strerror(k.err));
  else
    report_send(r, &k, errbuf, errlen);
  destroy(j);
  return r == SEND_OK || r == SEND_CANCELED;
}
