// SPDX-License-Identifier: GPL-3.0-or-later
// brj: command-line front end to libbrj.
//
//   brj hbp <in.pwg> <out.hbp> [-o key=value ...]   encode PWG raster to HBP
//   brj send <file.hbp> [--host H] [--port 9100]     send a file to the raw port
//   brj status [--host H]                            print device state and ink
//   brj scan [--host H] [--port N] [options] -o OUT   scan to PNM, PNG or JPEG
// H defaults to $BRJ_DEVICE_HOST.
#define _GNU_SOURCE
#include "brj.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <unistd.h>

#define IO_TIMEOUT_MS 60000

static int usage(void) {
  fputs("usage: brj hbp <in.pwg> <out.hbp> [-o key=value ...]\n"
        "       brj send <file.hbp> [--host H] [--port 9100]\n"
        "       brj status [--host H]\n"
        "       brj head <out.pjl> [--host H] [--port 9100]\n"
        "       brj scan [--host H] [--port N] [--source auto|flatbed|adf]\n"
        "                [--mode color|gray|lineart] [--resolution DPI]\n"
        "                [--area X,Y,W,H] [--brightness N] [--contrast N]\n"
        "                [--profile compat|windows-wia|windows-twain] -o OUT\n"
        "--host defaults to $BRJ_DEVICE_HOST\n"
        "\n"
        "hbp keys: media, media-type, sides, print-color-mode (color|monochrome),\n"
        "  print-quality (draft|normal|high), brother-quality (standard|photographic),\n"
        "  brother-halftone (diffusion|dither),\n"
        "  brother-transfer (quality|speed), brother-ink-save (on|off),\n"
        "  borderless (true|false), copies,\n"
        "  collate (true|false), landscape (true|false; the page was turned),\n"
        "  brother-bidirectional (auto|on|off),\n"
        "  brother-color-mode (auto|natural|vivid|none),\n"
        "  brother-color-enhancement (on|off) with brother-density,\n"
        "  brother-white-balance (-2..2), brother-brightness, brother-contrast,\n"
        "  brother-red, brother-green, brother-blue (-20..20),\n"
        "  brother-slow-drying (on|off), brother-two-sided-mode (normal|1|2),\n"
        "  brother-color-match (windows|printer), head=FILE (from `brj head`)\n"
        "\n"
        "scan: --area is in mm from the glass's top-left corner; OUT's extension\n"
        "  (.pnm .ppm .pgm .pbm .png .jpg .jpeg) picks the format; with %d in OUT\n"
        "  page n goes to OUT with %d replaced by n, else page n >= 2 to <stem>-n<ext>\n",
        stderr);
  return 2;
}

static bool parse_bool(const char *v, const char *yes, const char *no, bool *out) {
  if (strcmp(v, yes) == 0)
    *out = true;
  else if (strcmp(v, no) == 0)
    *out = false;
  else
    return false;
  return true;
}

// One `key=value`. false: unknown key or bad value (message printed).
static bool set_option(const char *kv, brj_hbp_request_t *rq, int *copies,
                       bool *collate, const char **head) {
  const char *eq = strchr(kv, '=');
  if (!eq || eq == kv) {
    fprintf(stderr, "brj: option '%s' is not key=value\n", kv);
    return false;
  }
  size_t klen = (size_t)(eq - kv);
  const char *v = eq + 1;
#define KEY(k) (klen == strlen(k) && strncmp(kv, k, klen) == 0)
  bool ok = true;
  if (KEY("media"))
    rq->media = v;
  else if (KEY("media-type"))
    rq->media_type = v;
  else if (KEY("sides")) {
    ok = strcmp(v, "one-sided") == 0 || strcmp(v, "two-sided-long-edge") == 0 ||
         strcmp(v, "two-sided-short-edge") == 0;
    rq->sides = v;
  }
  else if (KEY("print-color-mode"))
    ok = parse_bool(v, "color", "monochrome", &rq->color);
  else if (KEY("print-quality")) {
    if (strcmp(v, "draft") == 0)
      rq->quality = IPP_QUALITY_DRAFT;
    else if (strcmp(v, "normal") == 0)
      rq->quality = IPP_QUALITY_NORMAL;
    else if (strcmp(v, "high") == 0)
      rq->quality = IPP_QUALITY_HIGH;
    else
      ok = false;
  } else if (KEY("brother-quality"))
    // "standard" is the service's keyword; "normal" is kept for old scripts.
    ok = parse_bool(v, "photographic", "standard", &rq->photographic) ||
         parse_bool(v, "photographic", "normal", &rq->photographic);
  else if (KEY("brother-halftone"))
    ok = parse_bool(v, "dither", "diffusion", &rq->dither);
  else if (KEY("brother-transfer"))
    ok = parse_bool(v, "speed", "quality", &rq->speed_transfer);
  else if (KEY("brother-ink-save"))
    ok = parse_bool(v, "on", "off", &rq->ink_save);
  else if (KEY("brother-color-match"))
    ok = parse_bool(v, "printer", "windows", &rq->printer_colors);
  else if (KEY("brother-bidirectional")) {
    rq->bidirectional = strcmp(v, "auto") == 0 ? BRJ_BIDI_AUTO
                    : strcmp(v, "on") == 0 ? BRJ_BIDI_ON
                                           : BRJ_BIDI_OFF;
    ok = rq->bidirectional != BRJ_BIDI_OFF || strcmp(v, "off") == 0;
  } else if (KEY("brother-color-mode")) {
    static const char *const names[] = {"auto", "natural", "vivid", "none"};
    ok = false;
    for (int i = 0; i < 4; i++)
      if (strcmp(v, names[i]) == 0)
        rq->color_mode = (brj_colors_t)i, ok = true;
  } else if (KEY("brother-slow-drying"))
    ok = parse_bool(v, "on", "off", &rq->slow_drying);
  else if (KEY("brother-two-sided-mode")) {
    ok = strcmp(v, "normal") == 0 || strcmp(v, "1") == 0 || strcmp(v, "2") == 0;
    rq->duplex_mode = ok ? atoi(v) : 0;
  } else if (KEY("brother-color-enhancement"))
    ok = parse_bool(v, "on", "off", &rq->enhance);
  else if (strncmp(kv, "brother-", 8) == 0 && klen < 32) {
    char name[32] = "";
    memcpy(name, kv + 8, klen - 8);
    ok = brj_enhance_set(&rq->enhancement, name, v);
  } else if (KEY("head"))
    ok = *(*head = v) != '\0';
  else if (KEY("borderless"))
    ok = parse_bool(v, "true", "false", &rq->borderless);
  else if (KEY("landscape"))
    ok = parse_bool(v, "true", "false", &rq->landscape);
  else if (KEY("collate"))
    ok = parse_bool(v, "true", "false", collate);
  else if (KEY("copies")) {
    char *end;
    errno = 0;
    long n = strtol(v, &end, 10);
    ok = *v && !*end && errno == 0 && n >= 1 && n <= 999;
    if (ok)
      *copies = (int)n;
  } else {
    fprintf(stderr, "brj: unknown option '%.*s'\n", (int)klen, kv);
    return false;
  }
#undef KEY
  if (!ok)
    fprintf(stderr, "brj: bad value for %s\n", kv);
  return ok;
}

static const char *hbp_output_mode(int dirfd, const char *name, mode_t *mode) {
  struct stat st;
  if (fstatat(dirfd, name, &st, AT_SYMLINK_NOFOLLOW) == 0) {
    if (S_ISLNK(st.st_mode))
      return "output is a symbolic link";
    if (!S_ISREG(st.st_mode))
      return "output must be a regular file";
    if (faccessat(dirfd, name, W_OK, AT_EACCESS | AT_SYMLINK_NOFOLLOW) != 0)
      return strerror(errno);
    *mode = st.st_mode & 0777;
  } else {
    if (errno != ENOENT)
      return strerror(errno);
    // This CLI runs in a single thread. Keep the staging file private and
    // apply the requested creation mode after writing.
    mode_t mask = umask(0);
    umask(mask);
    *mode = 0644 & ~mask;
  }
  return NULL;
}

#define HBP_STAGE_SIZE (sizeof(".brj-hbp-") + 16)

static int open_hbp_staging(int dirfd, const char *name,
                            char staging[HBP_STAGE_SIZE]) {
  for (;;) {
    unsigned long long nonce;
    if (getentropy(&nonce, sizeof nonce) != 0)
      return -1;
    snprintf(staging, HBP_STAGE_SIZE, ".brj-hbp-%016llx", nonce);
    if (strcmp(staging, name) == 0)
      continue;
    int fd = openat(dirfd, staging, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd >= 0 || errno != EEXIST)
      return fd;
  }
}

// Takes ownership of the job on every path.
static bool publish_hbp(brj_hbp_job_t *j, const char *out, char *err, size_t errlen) {
  const char *slash = strrchr(out, '/');
  const char *name = slash ? slash + 1 : out;
  char *dir = slash ? strndup(out, (size_t)(name - out)) : strdup(".");
  bool ok = false;
  int dirfd = -1;
  char staging[HBP_STAGE_SIZE];
  const char *problem = NULL;
  if (!dir) {
    problem = "out of memory";
    goto done;
  }
  if (!*name) {
    problem = "output must name a regular file";
    goto done;
  }
  dirfd = open(dir, O_PATH | O_DIRECTORY | O_CLOEXEC);
  if (dirfd < 0) {
    problem = strerror(errno);
    goto done;
  }

  mode_t mode = 0;
  problem = hbp_output_mode(dirfd, name, &mode);
  if (problem)
    goto done;
  int fd = open_hbp_staging(dirfd, name, staging);
  if (fd < 0) {
    problem = strerror(errno);
    goto done;
  }
  ok = brj_hbp_finish_to_fd(j, fd, err, errlen);
  j = NULL;
  if (ok && fchmod(fd, mode) != 0)
    problem = strerror(errno);
  if (close(fd) != 0 && ok && !problem)
    problem = strerror(errno);
  // renameat replaces the final directory entry without following it.
  if (ok && !problem && renameat(dirfd, staging, dirfd, name) != 0)
    problem = strerror(errno);
  if (!ok || problem)
    unlinkat(dirfd, staging, 0);

done:
  if (problem)
    snprintf(err, errlen, "%s: %s", out, problem);
  if (dirfd >= 0)
    close(dirfd);
  free(dir);
  if (j)
    brj_hbp_abort(j);
  return ok && !problem;
}

static int cmd_hbp(int argc, char **argv) {
  const char *in = NULL, *out = NULL;
  brj_hbp_request_t rq = {.color = true, .quality = IPP_QUALITY_NORMAL};
  int copies = 1;
  bool collate = false;
  const char *head_file = NULL;
  for (int i = 0; i < argc; i++) {
    if (strcmp(argv[i], "-o") == 0) {
      if (++i >= argc)
        return usage();
      if (!set_option(argv[i], &rq, &copies, &collate, &head_file))
        return 1;
    } else if (!in)
      in = argv[i];
    else if (!out)
      out = argv[i];
    else
      return usage();
  }
  if (!in || !out)
    return usage();

  brj_hbp_settings_t s;
  char err[256] = {0};
  if (!brj_hbp_resolve(brj_model_j470dw(), &rq, &s, err, sizeof err)) {
    fprintf(stderr, "brj: %s\n", err);
    return 1;
  }
  if (s.warning[0])
    fprintf(stderr, "brj: warning: %s\n", s.warning);
  brj_head_t head;
  if (head_file && !brj_head_load(head_file, &head)) {
    fprintf(stderr, "brj: %s: not a file saved by `brj head`\n", head_file);
    return 1;
  }

  int ifd = open(in, O_RDONLY);
  if (ifd < 0) {
    fprintf(stderr, "brj: %s: %s\n", in, strerror(errno));
    return 1;
  }
  cups_raster_t *ras = cupsRasterOpen(ifd, CUPS_RASTER_READ);
  if (!ras) {
    fprintf(stderr, "brj: %s: not a raster file\n", in);
    close(ifd);
    return 1;
  }
  const char *tmp = getenv("TMPDIR");
  brj_hbp_cfg_t cfg = {
    .host = "-", .port = 0, // unused: output goes to a file
    .spool_dir = tmp && *tmp ? tmp : "/tmp",
    .max_attempts = 1, .io_timeout_ms = IO_TIMEOUT_MS,
    .head = head_file ? &head : NULL,
  };
  brj_hbp_job_t *j = brj_hbp_begin(&cfg, &s, copies, collate);
  if (!j) {
    fprintf(stderr, "brj: cannot create a spool file in %s\n", cfg.spool_dir);
    cupsRasterClose(ras);
    close(ifd);
    return 1;
  }

  bool ok = true;
  unsigned page = 0;
  unsigned char *line = NULL;
  cups_page_header2_t hdr;
  while (ok && cupsRasterReadHeader2(ras, &hdr)) {
    page++;
    unsigned char *l = realloc(line, hdr.cupsBytesPerLine ? hdr.cupsBytesPerLine : 1);
    if (!l) {
      snprintf(err, sizeof err, "out of memory");
      ok = false;
      break;
    }
    line = l;
    ok = brj_hbp_start_page(j, &hdr, page);
    for (unsigned y = 0; ok && y < hdr.cupsHeight; y++) {
      if (cupsRasterReadPixels(ras, line, hdr.cupsBytesPerLine) != hdr.cupsBytesPerLine) {
        snprintf(err, sizeof err, "%s: page %u truncated at line %u", in, page, y);
        ok = false;
        break;
      }
      ok = brj_hbp_write_line(j, y, line);
    }
    ok = ok && brj_hbp_end_page(j);
  }
  free(line);
  cupsRasterClose(ras);
  close(ifd);

  if (!ok) {
    // A libbrj error carries the reason; finish reports it and frees j.
    if (err[0])
      brj_hbp_abort(j);
    else
      brj_hbp_finish_to_fd(j, -1, err, sizeof err);
    fprintf(stderr, "brj: %s\n", err[0] ? err : "encoding failed");
    return 1;
  }
  if (!publish_hbp(j, out, err, sizeof err)) {
    fprintf(stderr, "brj: %s\n", err[0] ? err : "encoding failed");
    return 1;
  }
  return 0;
}

// --host H, --port N (when port is given) and one positional file (when
// file is given). false on anything else.
static bool parse_net_args(int argc, char **argv, const char **host, int *port,
                           const char **file) {
  for (int i = 0; i < argc; i++) {
    if (strcmp(argv[i], "--host") == 0 && i + 1 < argc)
      *host = argv[++i];
    else if (port && strcmp(argv[i], "--port") == 0 && i + 1 < argc) {
      char *end;
      long p = strtol(argv[++i], &end, 10);
      if (*end || p < 1 || p > 65535)
        return false;
      *port = (int)p;
    } else if (file && !*file && argv[i][0] != '-')
      *file = argv[i];
    else
      return false;
  }
  return true;
}

// false (message printed) when neither --host nor BRJ_DEVICE_HOST gave one.
static bool have_host(const char *host) {
  if (host && *host)
    return true;
  fputs("brj: no printer: pass --host or set BRJ_DEVICE_HOST\n", stderr);
  return false;
}

static int cmd_send(int argc, char **argv) {
  const char *host = getenv("BRJ_DEVICE_HOST"), *file = NULL;
  int port = 9100;
  if (!parse_net_args(argc, argv, &host, &port, &file) || !file)
    return usage();
  if (!have_host(host))
    return 2;
  FILE *f = fopen(file, "rb");
  if (!f) {
    fprintf(stderr, "brj: %s: %s\n", file, strerror(errno));
    return 1;
  }
  int fd = brj_net_connect(host, port, IO_TIMEOUT_MS);
  if (fd < 0) {
    fprintf(stderr, "brj: cannot connect to %s:%d: %s\n", host, port, strerror(errno));
    fclose(f);
    return 1;
  }
  unsigned char buf[65536];
  size_t n, sent = 0;
  bool ok = true;
  while (ok && (n = fread(buf, 1, sizeof buf, f)) > 0) {
    ok = brj_net_write_all(fd, buf, n, IO_TIMEOUT_MS, NULL, NULL);
    if (ok)
      sent += n;
  }
  if (ok && ferror(f)) {
    fprintf(stderr, "brj: %s: read error\n", file);
    ok = false;
  } else if (!ok)
    fprintf(stderr, "brj: connection lost after %zu bytes: %s\n", sent, strerror(errno));
  close(fd);
  fclose(f);
  if (ok)
    printf("sent %zu bytes to %s:%d\n", sent, host, port);
  return ok ? 0 : 1;
}

static const char *state_name(ipp_pstate_t s) {
  switch (s) {
  case IPP_PSTATE_IDLE: return "idle";
  case IPP_PSTATE_PROCESSING: return "processing";
  case IPP_PSTATE_STOPPED: return "stopped";
  default: return "unknown";
  }
}

static int cmd_status(int argc, char **argv) {
  const char *host = getenv("BRJ_DEVICE_HOST");
  if (!parse_net_args(argc, argv, &host, NULL, NULL))
    return usage();
  if (!have_host(host))
    return 2;
  brj_status_t st;
  if (!brj_status_query(host, 631, "/ipp/print", 10000, &st)) {
    fprintf(stderr, "brj: cannot query ipp://%s:631/ipp/print\n", host);
    return 1;
  }
  printf("state: %s\n", state_name(st.state));
  printf("reasons: %s\n", st.reasons[0] ? st.reasons : "none");
  for (size_t i = 0; i < st.num_markers; i++) {
    const brj_marker_t *m = &st.markers[i];
    if (m->level == BRJ_LEVEL_UNKNOWN)
      printf("ink %-3s unknown (low at %d%%)\n", m->name, m->low_level);
    else
      printf("ink %-3s %3d%% (low at %d%%)\n", m->name, m->level, m->low_level);
  }
  return 0;
}

// --- brj scan ---

static volatile sig_atomic_t interrupted;

static void on_sigint(int sig) {
  (void)sig;
  interrupted = 1;
}

static bool scan_canceled(void *ctx) {
  (void)ctx;
  return interrupted != 0;
}

static bool parse_int(const char *s, int lo, int hi, int *out) {
  char *end;
  errno = 0;
  long v = strtol(s, &end, 10);
  if (!*s || *end || errno || v < lo || v > hi)
    return false;
  *out = (int)v;
  return true;
}

// "X,Y,W,H" in mm (decimals allowed) -> hundredths of mm.
static bool parse_area(const char *s, brj_scan_area_t *a) {
  int v[4];
  const char *p = s;
  for (int i = 0; i < 4; i++) {
    char *end;
    errno = 0;
    double d = strtod(p, &end);
    if (end == p || errno || !isfinite(d) || fabs(d) > 100000.0)
      return false;
    v[i] = (int)lround(d * 100.0);
    if (i < 3 && *end != ',')
      return false;
    p = end + (i < 3);
    if (i == 3 && *end)
      return false;
  }
  *a = (brj_scan_area_t){v[0], v[1], v[2], v[3]};
  return true;
}

typedef struct {
  const char *out;
  brj_out_format_t fmt;
  int failed; // a write failed: its message is printed already
} scan_sink_t;

// Page n's file name: OUT with its first %d replaced by n, else OUT for page 1
// and <stem>-<n><ext> after.
static bool page_path(const char *out, unsigned n, char *buf, size_t cap) {
  const char *pct = strstr(out, "%d");
  int len;
  if (pct)
    len = snprintf(buf, cap, "%.*s%u%s", (int)(pct - out), out, n, pct + 2);
  else if (n == 1)
    len = snprintf(buf, cap, "%s", out);
  else {
    const char *slash = strrchr(out, '/');
    const char *dot = strrchr(out, '.');
    if (!dot || (slash && dot < slash) || dot == (slash ? slash + 1 : out))
      dot = out + strlen(out);
    len = snprintf(buf, cap, "%.*s-%u%s", (int)(dot - out), out, n, dot);
  }
  return len >= 0 && (size_t)len < cap;
}

static bool scan_on_page(void *ctx, const brj_scan_page_t *pg) {
  scan_sink_t *s = ctx;
  char path[4096], err[256];
  if (!page_path(s->out, pg->number, path, sizeof path)) {
    fprintf(stderr, "brj: page %u: output name too long\n", pg->number);
    s->failed = 1;
    return false;
  }
  if (!brj_scan_page_write(pg, s->fmt, path, err, sizeof err)) {
    fprintf(stderr, "brj: page %u: %s\n", pg->number, err);
    s->failed = 1;
    return false;
  }
  fprintf(stderr, "page %u: %ux%u, %d dpi -> %s\n", pg->number, pg->width, pg->height, pg->dpi,
          path);
  return true;
}

static int cmd_scan(int argc, char **argv) {
  const char *host = getenv("BRJ_DEVICE_HOST"), *out = NULL;
  brj_scan_request_t rq;
  brj_scan_request_default(&rq);
  brj_scan_opts_t o;
  brj_scan_opts_default(&o);
  brj_scan_profile_t profile = BRJ_SCAN_PROFILE_COMPAT;
  for (int i = 0; i < argc; i++) {
    const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
    if (!v)
      return usage();
    i++;
    if (strcmp(a, "--host") == 0)
      host = v;
    else if (strcmp(a, "--port") == 0) {
      if (!parse_int(v, 1, 65535, &o.port))
        return usage();
    } else if (strcmp(a, "-o") == 0)
      out = v;
    else if (strcmp(a, "--source") == 0) {
      if (strcmp(v, "auto") == 0)
        rq.source = BRJ_SCAN_SRC_AUTO;
      else if (strcmp(v, "flatbed") == 0)
        rq.source = BRJ_SCAN_SRC_FLATBED;
      else if (strcmp(v, "adf") == 0)
        rq.source = BRJ_SCAN_SRC_ADF;
      else
        return usage();
    } else if (strcmp(a, "--mode") == 0) {
      if (strcmp(v, "color") == 0)
        rq.mode = BRJ_SCAN_COLOR;
      else if (strcmp(v, "gray") == 0)
        rq.mode = BRJ_SCAN_GRAY;
      else if (strcmp(v, "lineart") == 0)
        rq.mode = BRJ_SCAN_LINEART;
      else
        return usage();
    } else if (strcmp(a, "--resolution") == 0) {
      if (!parse_int(v, 1, 100000, &rq.dpi))
        return usage();
    } else if (strcmp(a, "--brightness") == 0) {
      if (!parse_int(v, -1000, 1000, &rq.brightness))
        return usage();
    } else if (strcmp(a, "--contrast") == 0) {
      if (!parse_int(v, -1000, 1000, &rq.contrast))
        return usage();
    } else if (strcmp(a, "--profile") == 0) {
      if (!brj_scan_profile_from_name(v, &profile))
        return usage();
    } else if (strcmp(a, "--area") == 0) {
      if (!parse_area(v, &rq.area))
        return usage();
    } else
      return usage();
  }
  if (!out)
    return usage();
  scan_sink_t sink = {.out = out};
  if (!brj_out_format_from_path(out, &sink.fmt)) {
    fprintf(stderr, "brj: %s: unknown format (use .pnm .ppm .pgm .pbm .png .jpg .jpeg)\n", out);
    return 2;
  }
  if (sink.fmt == BRJ_OUT_JPEG && rq.mode == BRJ_SCAN_LINEART) {
    fputs("brj: JPEG cannot hold line-art; use .pbm or .png\n", stderr);
    return 2;
  }
  char err[256];
  const brj_model_t *model = brj_model_j470dw_scan(profile);
  if (!brj_scan_request_check(model, &rq, err, sizeof err)) {
    fprintf(stderr, "brj: %s\n", err);
    return 2;
  }
  if (!have_host(host))
    return 2;

  struct sigaction sa = {0};
  sa.sa_handler = on_sigint;
  sigemptyset(&sa.sa_mask);
  sigaction(SIGINT, &sa, NULL);
  o.canceled = scan_canceled;

  brj_scan_result_t r = brj_scan_run(model, host, &o, &rq, scan_on_page, &sink, err, sizeof err);
  if (r == BRJ_SCAN_OK)
    return 0;
  if (!(r == BRJ_SCAN_ERR_SINK && sink.failed))
    fprintf(stderr, "brj: scan failed: %s: %s\n", brj_scan_result_str(r), err);
  else
    fprintf(stderr, "brj: scan failed: %s\n", brj_scan_result_str(r));
  return 1;
}

// Saves the print head data. Queries only: prints nothing, changes nothing.
static int cmd_head(int argc, char **argv) {
  const char *host = getenv("BRJ_DEVICE_HOST"), *out = NULL;
  int port = 9100;
  if (!parse_net_args(argc, argv, &host, &port, &out) || !out)
    return usage();
  if (!have_host(host))
    return 2;
  brj_head_t h;
  char *raw;
  if (!brj_head_query(host, port, 30000, &h, &raw, NULL, NULL)) {
    fprintf(stderr, "brj: no print head data from %s:%d\n", host, port);
    return 1;
  }
  bool ok = brj_head_save(out, raw);
  if (!ok)
    fprintf(stderr, "brj: %s: %s\n", out, strerror(errno));
  free(raw);
  return ok ? 0 : 1;
}

int main(int argc, char **argv) {
  if (argc < 2)
    return usage();
  if (strcmp(argv[1], "hbp") == 0)
    return cmd_hbp(argc - 2, argv + 2);
  if (strcmp(argv[1], "send") == 0)
    return cmd_send(argc - 2, argv + 2);
  if (strcmp(argv[1], "status") == 0)
    return cmd_status(argc - 2, argv + 2);
  if (strcmp(argv[1], "head") == 0)
    return cmd_head(argc - 2, argv + 2);
  if (strcmp(argv[1], "scan") == 0)
    return cmd_scan(argc - 2, argv + 2);
  return usage();
}
