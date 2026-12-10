// SPDX-License-Identifier: GPL-3.0-or-later
#define _POSIX_C_SOURCE 200809L
#include "buttons_conf.h"
#include "test.h"

#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

static void defaults(brj_buttons_conf_t *c) {
  brj_buttons_conf_default(c, "/home/u", "my-very-long-hostname.lan");
}

TEST(conf_defaults) {
  brj_buttons_conf_t c;
  defaults(&c);
  ASSERT_TRUE(c.enabled);
  ASSERT_EQ_STR("my-very-long-ho", c.lcd_name);
  ASSERT_EQ_STR("/home/u/Pictures/Scans", c.folder);
  for (int i = 0; i < BRJ_SKEY_FUNC_COUNT; i++) {
    bool ocr = i == BRJ_SKEY_OCR;
    ASSERT_EQ_INT(BRJ_SCAN_SRC_AUTO, c.action[i].source);
    ASSERT_EQ_INT(ocr ? BRJ_SCAN_GRAY : BRJ_SCAN_COLOR, c.action[i].mode);
    ASSERT_EQ_INT(i == BRJ_SKEY_EMAIL ? 200 : 300, c.action[i].dpi);
    ASSERT_EQ_INT(ocr ? BRJ_OUT_PNG : BRJ_OUT_JPEG, c.action[i].format);
    ASSERT_EQ_STR("", c.action[i].command);
  }
  brj_buttons_conf_default(&c, "/home/u", "\"\";;");
  ASSERT_EQ_STR("Linux", c.lcd_name);
}

static bool set(brj_buttons_conf_t *c, const char *key, const char *value) {
  char err[256];
  return brj_buttons_conf_set(c, key, value, "/home/u", err, sizeof(err));
}

static bool load(const char *path, brj_buttons_conf_t *c) {
  char err[256];
  return brj_buttons_conf_load(brj_model_j470dw(), path, "/home/u",
                               "my-very-long-hostname.lan", c, err, sizeof(err));
}

TEST(conf_roundtrip) {
  char dir[] = "/tmp/brj-buttons-conf-XXXXXX", path[128], err[256];
  ASSERT_TRUE(mkdtemp(dir));
  snprintf(path, sizeof(path), "%s/buttons.conf", dir);
  brj_buttons_conf_t c, loaded;
  defaults(&c);
  ASSERT_TRUE(set(&c, "enabled", "no"));
  ASSERT_TRUE(set(&c, "lcd_name", "other name"));
  ASSERT_TRUE(set(&c, "folder", "/a dir"));
  const char *fields[] = {"source", "mode", "dpi", "format", "command"};
  for (int i = 0; i < BRJ_SKEY_FUNC_COUNT; i++) {
    const char *values[] = {"feeder", i == BRJ_SKEY_OCR ? "color" : "gray", "600",
                            i == BRJ_SKEY_OCR ? "jpeg" : "png", "printf 'a=b'"};
    for (size_t j = 0; j < sizeof(fields) / sizeof(*fields); j++) {
      char key[64];
      snprintf(key, sizeof(key), "%s_%s", brj_skey_func_name(i), fields[j]);
      ASSERT_TRUE(set(&c, key, values[j]));
    }
  }
  ASSERT_TRUE(brj_buttons_conf_save(&c, path, err, sizeof(err)));
  struct stat st;
  ASSERT_EQ_INT(0, stat(path, &st));
  ASSERT_EQ_INT(0600, st.st_mode & 0777);
  ASSERT_TRUE(load(path, &loaded));
  unlink(path);
  rmdir(dir);
  ASSERT_TRUE(memcmp(&c, &loaded, sizeof(c)) == 0);
}

TEST(conf_missing_file_is_default) {
  char dir[] = "/tmp/brj-buttons-conf-XXXXXX", path[128];
  ASSERT_TRUE(mkdtemp(dir));
  snprintf(path, sizeof(path), "%s/buttons.conf", dir);
  brj_buttons_conf_t c, expected;
  defaults(&expected);
  ASSERT_TRUE(load(path, &c));
  rmdir(dir);
  ASSERT_TRUE(memcmp(&c, &expected, sizeof(c)) == 0);
}

TEST(conf_missing_file_validates_defaults) {
  // A long HOME overflows the default folder, so the defaults are invalid.
  char home[1200], err[256];
  memset(home, '/', sizeof(home) - 1);
  home[sizeof(home) - 1] = '\0';
  brj_buttons_conf_t c;
  ASSERT_TRUE(!brj_buttons_conf_load(brj_model_j470dw(), "/nonexistent/buttons.conf",
                                     home, "host", &c, err, sizeof(err)));
  ASSERT_TRUE(strstr(err, "folder"));
}

TEST(conf_rejects_newline_in_command) {
  brj_buttons_conf_t c;
  defaults(&c);
  ASSERT_TRUE(!set(&c, "ocr_command", "a\nb"));
}

TEST(conf_rejects_lineart_jpeg) {
  brj_buttons_conf_t c;
  char err[256];
  defaults(&c);
  ASSERT_TRUE(set(&c, "file_mode", "lineart"));
  ASSERT_TRUE(set(&c, "file_format", "jpeg"));
  ASSERT_TRUE(!brj_buttons_conf_check(brj_model_j470dw(), &c, err, sizeof(err)));
  ASSERT_TRUE(strstr(err, "file"));
}

TEST(conf_rejects_bad_values) {
  brj_buttons_conf_t c;
  defaults(&c);
  ASSERT_TRUE(!set(&c, "image_dpi", "250"));
  ASSERT_TRUE(!set(&c, "folder", "relative/path"));
  ASSERT_TRUE(!set(&c, "lcd_name", "a;b"));
  ASSERT_TRUE(!set(&c, "email_source", "adf2"));
}

TEST(conf_tilde_expands) {
  brj_buttons_conf_t c;
  defaults(&c);
  ASSERT_TRUE(set(&c, "folder", "~/Scans"));
  ASSERT_EQ_STR("/home/u/Scans", c.folder);
}

TEST(conf_unknown_key_ignored_on_load) {
  char path[] = "/tmp/brj-buttons-conf-XXXXXX";
  int fd = mkstemp(path);
  ASSERT_TRUE(fd >= 0);
  FILE *fp = fdopen(fd, "w");
  ASSERT_TRUE(fp);
  fputs("future_key=unknown\nimage_unknown=maybe\nlcd_name=other\n", fp);
  ASSERT_EQ_INT(0, fclose(fp));
  brj_buttons_conf_t c;
  bool ok = load(path, &c);
  unlink(path);
  ASSERT_TRUE(ok);
  ASSERT_EQ_STR("other", c.lcd_name);
}

TEST(conf_command_keeps_equals_and_spaces) {
  char path[] = "/tmp/brj-buttons-conf-XXXXXX";
  int fd = mkstemp(path);
  ASSERT_TRUE(fd >= 0);
  close(fd);
  char err[256];
  brj_buttons_conf_t c, loaded;
  defaults(&c);
  const char *command = "ocrmypdf -l eng+pol \"$1\" out=x.pdf";
  ASSERT_TRUE(set(&c, "ocr_command", command));
  ASSERT_TRUE(brj_buttons_conf_save(&c, path, err, sizeof(err)));
  bool ok = load(path, &loaded);
  unlink(path);
  ASSERT_TRUE(ok);
  ASSERT_EQ_STR(command, loaded.action[BRJ_SKEY_OCR].command);
}

RUN_TESTS()
