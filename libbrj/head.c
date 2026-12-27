// SPDX-License-Identifier: GPL-3.0-or-later
// Tests: tests/test_head.c.
#define _POSIX_C_SOURCE 200809L
#include "head.h"
#include "net.h"
#include "util.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define UEL "\x1b%-12345X"
#define MAX_REPLY 65536
static const char planes[] = "KCMY";

static int hex(char c) {
  return c >= '0' && c <= '9'   ? c - '0'
         : c >= 'A' && c <= 'F' ? c - 'A' + 10
         : c >= 'a' && c <= 'f' ? c - 'a' + 10
                                : -1;
}

// The value quoted on the line after "@PJL <verb> <name>": n bytes of hex
// followed by their 8-bit sum.
static bool item(const char *t, const char *name, uint8_t *out, size_t n) {
  char key[48];
  int klen = snprintf(key, sizeof key, "@PJL DINQUIRE %s", name);
  const char *p = t;
  for (;; p += klen) {
    p = strstr(p, key);
    if (!p)
      return false;
    if (p[klen] == '\r' || p[klen] == '\n')
      break;
  }
  p += klen;
  p += strspn(p, "\r\n");
  if (*p++ != '"')
    return false;
  unsigned sum = 0;
  for (size_t i = 0; i <= n; i++, p += 2) {
    int a = hex(p[0]), b = a < 0 ? -1 : hex(p[1]);
    if (b < 0)
      return false;
    uint8_t v = (uint8_t)(a << 4 | b);
    if (i == n)
      return v == (uint8_t)sum && p[2] == '"';
    out[i] = v;
    sum += v;
  }
  return false;
}

bool brj_head_parse(const char *replies, size_t len, brj_head_t *h) {
  char *t = malloc(len + 1);
  if (!t)
    return false;
  memcpy(t, replies, len);
  t[len] = '\0';
  memset(h, 0, sizeof *h);
  bool ok = true;
  char name[32];
  for (int c = 0; ok && c < 4; c++)
    for (int k = 0; ok && k < 3; k++) {
      static const size_t part[3] = {100, 100, 11};
      for (size_t i = 0, at = 0; ok && i < 3; at += part[i++]) {
        snprintf(name, sizeof name, "%c%dPARAM%zu", planes[c], k + 1, i);
        ok = item(t, name, h->nozzle[k][c] + at, part[i]);
      }
    }
  for (int i = 0; ok && i < 8; i++) {
    snprintf(name, sizeof name, "KCMYRATIO%d", i);
    ok = item(t, name, h->ratio[i], 16);
  }
  for (int i = 0; ok && i < 9; i++) {
    snprintf(name, sizeof name, "KCMYCORRECTION%d", i);
    ok = item(t, name, h->correction + 85 * i, 85);
  }
  uint8_t d[8];
  ok = ok && item(t, "DROPLETCORRECTION0", d, 8);
  for (int i = 0; ok && i < 4; i++) {
    h->droplet[i] = (uint16_t)(d[2 * i] << 8 | d[2 * i + 1]);
    // A misread here would drown or blank the page; real heads sit near 1000.
    ok = h->droplet[i] >= 500 && h->droplet[i] <= 2000;
  }
  free(t);
  return ok;
}

// Sends one batch and reads until each query is answered (one form feed each).
static bool batch(int fd, const char *q, int want, int64_t deadline, char *buf,
                  size_t *n, bool (*canceled)(void *), void *ctx) {
  int left = (int)(deadline - brj_now_ms());
  if (left <= 0 || !brj_net_write_all(fd, q, strlen(q), left, canceled, ctx))
    return false;
  while (want > 0) {
    left = (int)(deadline - brj_now_ms());
    if (left <= 0 || *n + 1 >= MAX_REPLY)
      return false;
    ssize_t r = brj_net_read_some(fd, buf + *n, MAX_REPLY - 1 - *n, left,
                                  canceled, ctx);
    if (r <= 0)
      return false;
    for (ssize_t i = 0; i < r; i++)
      want -= buf[*n + (size_t)i] == '\f';
    *n += (size_t)r;
  }
  return true;
}

bool brj_head_query(const char *host, int port, int timeout_ms, brj_head_t *h,
                    char **raw, bool (*canceled)(void *ctx), void *ctx) {
  int64_t deadline = brj_now_ms() + timeout_ms;
  if (raw)
    *raw = NULL;
  int fd = brj_net_connect_cancelable(host, port, timeout_ms, canceled, ctx);
  if (fd < 0)
    return false;
  char *buf = malloc(MAX_REPLY), q[1024];
  size_t n = 0;
  bool ok = buf != NULL;
  for (int c = 0; ok && c < 5; c++) { // K, C, M, Y, then the shared tables
    int want = 0;
    size_t len = (size_t)snprintf(q, sizeof q, "%s", UEL);
    if (c < 4) {
      for (int k = 1; k <= 3; k++)
        for (int i = 0; i < 3; i++, want++)
          len += (size_t)snprintf(q + len, sizeof q - len,
                                  "@PJL DINQUIRE %c%dPARAM%d\r\n", planes[c], k, i);
    } else {
      for (int i = 0; i < 8; i++, want++)
        len += (size_t)snprintf(q + len, sizeof q - len,
                                "@PJL DINQUIRE KCMYRATIO%d\r\n", i);
      for (int i = 0; i < 9; i++, want++)
        len += (size_t)snprintf(q + len, sizeof q - len,
                                "@PJL DINQUIRE KCMYCORRECTION%d\r\n", i);
      len += (size_t)snprintf(q + len, sizeof q - len,
                              "@PJL DINQUIRE DROPLETCORRECTION0\r\n");
      want++;
    }
    snprintf(q + len, sizeof q - len, "%s", UEL);
    ok = batch(fd, q, want, deadline, buf, &n, canceled, ctx);
  }
  close(fd);
  if (ok) {
    buf[n] = '\0';
    ok = strlen(buf) == n && brj_head_parse(buf, n, h);
  }
  if (ok && raw)
    *raw = buf;
  else
    free(buf);
  return ok;
}

bool brj_head_save(const char *path, const char *raw) {
  char tmp[PATH_MAX];
  if (snprintf(tmp, sizeof tmp, "%s.XXXXXX", path) >= (int)sizeof tmp)
    return false;
  int fd = mkstemp(tmp); // mode 0600
  if (fd < 0)
    return false;
  FILE *f = fdopen(fd, "wb");
  if (!f)
    close(fd);
  bool ok = f && fputs(raw, f) != EOF;
  if (f && fclose(f) != 0)
    ok = false;
  if (ok && rename(tmp, path) == 0)
    return true;
  unlink(tmp);
  return false;
}

bool brj_head_load(const char *path, brj_head_t *h) {
  FILE *f = fopen(path, "rb");
  if (!f)
    return false;
  char *buf = malloc(MAX_REPLY);
  size_t n = buf ? fread(buf, 1, MAX_REPLY, f) : 0;
  fclose(f);
  bool ok = n > 0 && n < MAX_REPLY && brj_head_parse(buf, n, h);
  free(buf);
  return ok;
}

void brj_head_levels(const brj_head_t *h, unsigned row, unsigned sizes,
                     const int16_t (*base)[4], int16_t out[BRJ_NOZZLES][4][4]) {
  // A row: [ratio row, 4 table numbers per plane for sizes 3, 2, 1, 4].
  static const int level[4] = {2, 1, 0, 3};
  const int top = sizes == 3 ? 0 : 3; // where the largest size is in level[]
  const uint8_t *e = h->correction + 17 * row;
  const uint8_t *w = h->ratio[e[0] > 7 ? 7 : e[0]];
  for (int c = 0; c < 4; c++) {
    const uint8_t *nz[4];
    int off[4] = {0};
    for (int k = 0; k < 4; k++) {
      uint8_t t = e[1 + 4 * c + k];
      nz[k] = h->nozzle[t > 2 ? 2 : t][c];
    }
    // A largest dot worth more than full ink already allows for strong
    // nozzles; the part it covers, up to the row's own mark, comes off again.
    int full = base[c][level[top]];
    int ratio = w[4 * c + top] < 64 ? 64 : w[4 * c + top];
    int spare = (full - 1023) * 128 / ratio;
    if (full >= 0x600 && spare > 0) {
      int over = nz[top][BRJ_NOZZLES] > spare ? nz[top][BRJ_NOZZLES] - spare : 0;
      for (int k = 0; k < 4; k++)
        off[k] = nz[k][BRJ_NOZZLES] - over;
    }
    for (int k = 0; k < 4; k++)
      for (int n = 0; n < BRJ_NOZZLES; n++) {
        int v = nz[k][n] > 0xF7 ? nz[k][n] * 4 - 0x2E8 : nz[k][n];
        v -= off[k];
        out[n][c][level[k]] = (int16_t)(
            (v * w[4 * c + k] / 128 + 1023) * base[c][level[k]] / 1023);
      }
  }
}

enum { RETRY_SLOTS = 16, RETRY_SECONDS = 10 * 60 };
static struct {
  char host[256];
  time_t at; // ask again from then on
} retry[RETRY_SLOTS];

bool brj_head_may_ask(const char *host, time_t now) {
  for (int i = 0; i < RETRY_SLOTS; i++)
    if (strcmp(retry[i].host, host) == 0)
      return now >= retry[i].at;
  return true;
}

void brj_head_asked(const char *host, time_t now, bool ok, bool canceled) {
  if (!ok && canceled)
    return;
  int slot = 0; // this printer's, else the one that runs out first
  for (int i = 0; i < RETRY_SLOTS; i++) {
    if (strcmp(retry[i].host, host) == 0) {
      slot = i;
      break;
    }
    if (retry[i].at < retry[slot].at)
      slot = i;
  }
  snprintf(retry[slot].host, sizeof retry[slot].host, "%s", host);
  retry[slot].at = ok ? 0 : now + RETRY_SECONDS;
}
