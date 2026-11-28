// brj: command-line front end to libbrj.
//
//   brj hbp <in.pwg> <out.hbp> [-o key=value ...]   encode PWG raster to HBP
//   brj send <file.hbp> [--host H] [--port 9100]     send a file to the raw port
//   brj status [--host H]                            print device state and ink
// H defaults to $BRJ_DEVICE_HOST.
#define _POSIX_C_SOURCE 200809L
#include "brj.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define IO_TIMEOUT_MS 60000

static int usage(void) {
  fputs("usage: brj hbp <in.pwg> <out.hbp> [-o key=value ...]\n"
        "       brj send <file.hbp> [--host H] [--port 9100]\n"
        "       brj status [--host H]\n"
        "--host defaults to $BRJ_DEVICE_HOST\n"
        "\n"
        "hbp keys: media, media-type, sides, print-color-mode (color|monochrome),\n"
        "  print-quality (draft|normal|high), brother-quality (standard|photographic),\n"
        "  brother-ink-save (on|off), borderless (true|false), copies\n",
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
static bool set_option(const char *kv, brj_hbp_request_t *rq, int *copies) {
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
  else if (KEY("brother-ink-save"))
    ok = parse_bool(v, "on", "off", &rq->ink_save);
  else if (KEY("borderless"))
    ok = parse_bool(v, "true", "false", &rq->borderless);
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

static int cmd_hbp(int argc, char **argv) {
  const char *in = NULL, *out = NULL;
  brj_hbp_request_t rq = {.color = true, .quality = IPP_QUALITY_NORMAL};
  int copies = 1;
  for (int i = 0; i < argc; i++) {
    if (strcmp(argv[i], "-o") == 0) {
      if (++i >= argc)
        return usage();
      if (!set_option(argv[i], &rq, &copies))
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
  char err[256];
  if (!brj_hbp_resolve(brj_model_j470dw(), &rq, &s, err, sizeof err)) {
    fprintf(stderr, "brj: %s\n", err);
    return 1;
  }
  if (s.warning[0])
    fprintf(stderr, "brj: warning: %s\n", s.warning);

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
  };
  brj_hbp_job_t *j = brj_hbp_begin(&cfg, &s, copies);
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

  int ofd = -1;
  if (ok) {
    ofd = open(out, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (ofd < 0) {
      snprintf(err, sizeof err, "%s: %s", out, strerror(errno));
      ok = false;
    }
  }
  if (!ok) {
    // A libbrj error carries the reason; finish reports it and frees j.
    char jerr[256];
    if (!err[0] && !brj_hbp_finish_to_fd(j, -1, jerr, sizeof jerr))
      snprintf(err, sizeof err, "%s", jerr);
    else if (err[0])
      brj_hbp_abort(j);
    fprintf(stderr, "brj: %s\n", err[0] ? err : "encoding failed");
    return 1;
  }
  ok = brj_hbp_finish_to_fd(j, ofd, err, sizeof err);
  if (close(ofd) != 0 && ok) {
    snprintf(err, sizeof err, "%s: %s", out, strerror(errno));
    ok = false;
  }
  if (!ok) {
    fprintf(stderr, "brj: %s\n", err);
    unlink(out);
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

int main(int argc, char **argv) {
  if (argc < 2)
    return usage();
  if (strcmp(argv[1], "hbp") == 0)
    return cmd_hbp(argc - 2, argv + 2);
  if (strcmp(argv[1], "send") == 0)
    return cmd_send(argc - 2, argv + 2);
  if (strcmp(argv[1], "status") == 0)
    return cmd_status(argc - 2, argv + 2);
  return usage();
}
