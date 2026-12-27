// SPDX-License-Identifier: GPL-3.0-or-later
// Print head data: parsing, cache file and corrections (libbrj/head.c).
#define _GNU_SOURCE
#include "head.h"
#include "test.h"

#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

static char buf[65536];
static size_t len;

static void item(const char *name, const uint8_t *v, size_t n) {
  unsigned sum = 0;
  len += (size_t)sprintf(buf + len, "@PJL DINQUIRE %s\r\n\"", name);
  for (size_t i = 0; i < n; sum += v[i++])
    len += (size_t)sprintf(buf + len, "%02X", v[i]);
  len += (size_t)sprintf(buf + len, "%02X\"\r\n\f", sum & 0xFF);
}

// A made-up head: nozzle 5 of cyan table 1 is strong, everything else 0.
static void build(unsigned droplet_k) {
  len = 0;
  char name[32];
  uint8_t v[100];
  for (int c = 0; c < 4; c++)
    for (int k = 1; k <= 3; k++)
      for (int i = 0; i < 3; i++) {
        memset(v, 0, sizeof v);
        if (c == 1 && k == 1 && i == 0)
          v[5] = 0x40, v[6] = 0xF8;
        snprintf(name, sizeof name, "%c%dPARAM%d", "KCMY"[c], k, i);
        item(name, v, i == 2 ? 11 : 100);
      }
  for (int i = 0; i < 8; i++) {
    memset(v, 0x80, sizeof v);
    snprintf(name, sizeof name, "KCMYRATIO%d", i);
    item(name, v, 16);
  }
  for (int i = 0; i < 9; i++) {
    memset(v, 0, sizeof v);
    snprintf(name, sizeof name, "KCMYCORRECTION%d", i);
    item(name, v, 85);
  }
  const uint8_t d[8] = {(uint8_t)(droplet_k >> 8), (uint8_t)droplet_k,
                        0x04, 0x57, 0x04, 0x57, 0x04, 0x57};
  item("DROPLETCORRECTION0", d, 8);
}

TEST(parse_and_correct) {
  build(1096);
  brj_head_t h;
  ASSERT_TRUE(brj_head_parse(buf, len, &h));
  ASSERT_EQ_INT(h.droplet[0], 1096);
  ASSERT_EQ_INT(h.droplet[3], 1111);
  int16_t base[4][4], out[BRJ_NOZZLES][4][4];
  for (int c = 0; c < 4; c++)
    for (int k = 0; k < 4; k++)
      base[c][k] = (int16_t)(200 * (k + 1));
  brj_head_plain_levels(&h, (const int16_t(*)[4])base, out);
  for (int k = 0; k < 4; k++) {
    ASSERT_EQ_INT(out[4][1][k], base[1][k]);
    ASSERT_EQ_INT(out[5][0][k], base[0][k]);
    ASSERT_EQ_INT(out[5][1][k], (64 + 1023) * base[1][k] / 1023);
    // Above 0xF7 the scale is four times coarser: 0xF8 is 248.
    ASSERT_EQ_INT(out[6][1][k], (248 + 1023) * base[1][k] / 1023);
  }
}

TEST(rejects_damage) {
  brj_head_t h;
  build(1096);
  ASSERT_TRUE(!brj_head_parse(buf, len / 2, &h));
  char *p = strstr(buf, "M2PARAM1");
  p[14] = p[14] == '0' ? '1' : '0'; // checksum no longer fits
  ASSERT_TRUE(!brj_head_parse(buf, len, &h));
  build(0); // would print nothing in black
  ASSERT_TRUE(!brj_head_parse(buf, len, &h));
  ASSERT_TRUE(!brj_head_parse("", 0, &h));
}

TEST(cache_file) {
  const char *t = getenv("TMPDIR");
  char dir[512], path[600];
  snprintf(dir, sizeof dir, "%s/brj-head-XXXXXX", t && *t ? t : "/tmp");
  ASSERT_TRUE(mkdtemp(dir) != NULL);
  snprintf(path, sizeof path, "%s/h.pjl", dir);
  brj_head_t a, b;
  ASSERT_TRUE(!brj_head_load(path, &a));
  build(1096);
  ASSERT_TRUE(brj_head_parse(buf, len, &a));
  ASSERT_TRUE(brj_head_save(path, buf));
  struct stat st;
  ASSERT_TRUE(stat(path, &st) == 0 && (st.st_mode & 0777) == 0600);
  ASSERT_TRUE(brj_head_load(path, &b));
  ASSERT_TRUE(memcmp(&a, &b, sizeof a) == 0);
  unlink(path);
  rmdir(dir);
}

// A printer that can't answer is left alone for ten minutes. A cancelled job
// says nothing about the printer, and one printer nothing about another.
TEST(retry_is_per_printer) {
  ASSERT_TRUE(brj_head_may_ask("a", 1000));
  brj_head_asked("a", 1000, false, true);
  ASSERT_TRUE(brj_head_may_ask("a", 1000));
  brj_head_asked("a", 1000, false, false);
  ASSERT_TRUE(!brj_head_may_ask("a", 1599));
  ASSERT_TRUE(brj_head_may_ask("b", 1000));
  ASSERT_TRUE(brj_head_may_ask("a", 1600));
  brj_head_asked("a", 2000, false, false);
  brj_head_asked("a", 2001, true, false);
  ASSERT_TRUE(brj_head_may_ask("a", 2001));
  char name[16]; // more printers than slots: the newest failure still counts
  for (int i = 0; i < 40; i++) {
    snprintf(name, sizeof name, "p%d", i);
    brj_head_asked(name, 3000 + i, false, false);
    ASSERT_TRUE(!brj_head_may_ask(name, 3000 + i));
  }
}

RUN_TESTS()
