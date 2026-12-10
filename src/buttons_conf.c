// SPDX-License-Identifier: GPL-3.0-or-later
#define _POSIX_C_SOURCE 200809L
#include "buttons_conf.h"

#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static const char *const sources[] = {
  [BRJ_SCAN_SRC_AUTO] = "auto", [BRJ_SCAN_SRC_FLATBED] = "glass", [BRJ_SCAN_SRC_ADF] = "feeder"
};
static const char *const modes[] = {
  [BRJ_SCAN_COLOR] = "color", [BRJ_SCAN_GRAY] = "gray", [BRJ_SCAN_LINEART] = "lineart"
};
static const char *const formats[] = {
  [BRJ_OUT_PNG] = "png", [BRJ_OUT_JPEG] = "jpeg"
};
#define COUNT(a) (sizeof(a) / sizeof(*(a)))

static bool fail(char *err, size_t len, const char *fmt, ...) {
  if (err && len) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err, len, fmt, ap);
    va_end(ap);
  }
  return false;
}

static bool single_line(const char *s, size_t size) {
  return strnlen(s, size) < size && !strpbrk(s, "\r\n");
}

void brj_buttons_conf_default(brj_buttons_conf_t *c, const char *home, const char *hostname) {
  memset(c, 0, sizeof(*c));
  c->enabled = true;
  size_t used = 0;
  for (; *hostname && used + 1 < sizeof(c->lcd_name); hostname++) {
    char candidate[] = {*hostname, 0};
    if (brj_skey_name_valid(candidate))
      c->lcd_name[used++] = *hostname;
  }
  if (!used)
    strcpy(c->lcd_name, "Linux");

  int n = snprintf(c->folder, sizeof(c->folder), "%s%sPictures/Scans", home,
                   *home && home[strlen(home) - 1] == '/' ? "" : "/");
  if (n < 0 || (size_t)n >= sizeof(c->folder))
    c->folder[0] = '\0';
  for (int i = 0; i < BRJ_SKEY_FUNC_COUNT; i++) {
    c->action[i].source = BRJ_SCAN_SRC_AUTO;
    c->action[i].mode = i == BRJ_SKEY_OCR ? BRJ_SCAN_GRAY : BRJ_SCAN_COLOR;
    c->action[i].dpi = i == BRJ_SKEY_EMAIL ? 200 : 300;
    c->action[i].format = i == BRJ_SKEY_OCR ? BRJ_OUT_PNG : BRJ_OUT_JPEG;
  }
}

bool brj_buttons_conf_check(const brj_model_t *m, const brj_buttons_conf_t *c,
                            char *err, size_t errlen) {
  if (!single_line(c->lcd_name, sizeof(c->lcd_name)) || !brj_skey_name_valid(c->lcd_name))
    return fail(err, errlen, "Invalid lcd_name");
  if (c->folder[0] != '/' || !single_line(c->folder, sizeof(c->folder)))
    return fail(err, errlen, "folder must be an absolute path on one line");
  for (int i = 0; i < BRJ_SKEY_FUNC_COUNT; i++) {
    const brj_button_action_t *a = &c->action[i];
    const char *name = brj_skey_func_name(i);
    if ((unsigned)a->source >= COUNT(sources))
      return fail(err, errlen, "Invalid %s_source", name);
    if ((unsigned)a->mode >= COUNT(modes))
      return fail(err, errlen, "Invalid %s_mode", name);
    if (!brj_scan_caps_has_dpi(m->scan, a->dpi))
      return fail(err, errlen, "Unsupported %s_dpi: %d", name, a->dpi);
    if (a->format != BRJ_OUT_PNG && a->format != BRJ_OUT_JPEG)
      return fail(err, errlen, "Invalid %s_format", name);
    if (a->mode == BRJ_SCAN_LINEART && a->format == BRJ_OUT_JPEG)
      return fail(err, errlen, "%s: lineart requires PNG", name);
    if (!single_line(a->command, sizeof(a->command)))
      return fail(err, errlen, "Invalid %s_command", name);
  }
  return true;
}

static int lookup(const char *value, const char *const *names, size_t count) {
  for (size_t i = 0; i < count; i++)
    if (names[i] && !strcmp(names[i], value))
      return i;
  return -1;
}

static void copy_value(char *dest, size_t size, const char *value) {
  memset(dest, 0, size);
  strcpy(dest, value);
}

static bool set_action(brj_button_action_t *a, const char *field, const char *value,
                       const brj_model_t *model) {
  if (!strcmp(field, "source")) {
    int source = lookup(value, sources, COUNT(sources));
    if (source < 0)
      return false;
    a->source = source;
  } else if (!strcmp(field, "mode")) {
    int mode = lookup(value, modes, COUNT(modes));
    if (mode < 0)
      return false;
    a->mode = mode;
  } else if (!strcmp(field, "format")) {
    int format = lookup(value, formats, COUNT(formats));
    if (format < 0)
      return false;
    a->format = format;
  } else if (!strcmp(field, "dpi")) {
    if (*value < '0' || *value > '9')
      return false;
    char *end;
    errno = 0;
    long dpi = strtol(value, &end, 10);
    if (errno || *end || dpi > INT_MAX || !brj_scan_caps_has_dpi(model->scan, (int)dpi))
      return false;
    a->dpi = (int)dpi;
  } else if (!strcmp(field, "command")) {
    if (!single_line(value, sizeof(a->command)))
      return false;
    copy_value(a->command, sizeof(a->command), value);
  }
  return true;
}

static bool set_value(brj_buttons_conf_t *c, const char *key, const char *value,
                      const char *home, const brj_model_t *model) {
  if (!strcmp(key, "enabled")) {
    if (strcmp(value, "yes") && strcmp(value, "no"))
      return false;
    c->enabled = !strcmp(value, "yes");
  } else if (!strcmp(key, "lcd_name")) {
    if (!brj_skey_name_valid(value))
      return false;
    copy_value(c->lcd_name, sizeof(c->lcd_name), value);
  } else if (!strcmp(key, "folder")) {
    char folder[sizeof(c->folder)];
    int len;
    if (!strncmp(value, "~/", 2) && home[0] == '/') {
      bool slash = home[strlen(home) - 1] == '/';
      len = snprintf(folder, sizeof(folder), "%s%s", home, value + (slash ? 2 : 1));
    } else {
      len = snprintf(folder, sizeof(folder), "%s", value);
    }
    if (len < 0 || (size_t)len >= sizeof(folder) || folder[0] != '/' ||
        !single_line(folder, sizeof(folder)))
      return false;
    copy_value(c->folder, sizeof(c->folder), folder);
  } else {
    const char *field = strchr(key, '_');
    if (field && field - key < 6) {
      char name[6] = {0};
      brj_skey_func_t f;
      memcpy(name, key, field - key);
      if (brj_skey_func_parse(name, &f))
        return set_action(&c->action[f], field + 1, value, model);
    }
  }
  return true;
}

bool brj_buttons_conf_set(brj_buttons_conf_t *c, const char *key, const char *value,
                          const char *home, char *err, size_t errlen) {
  return set_value(c, key, value, home, brj_model_j470dw()) ||
         fail(err, errlen, "Invalid value for %s", key);
}

bool brj_buttons_conf_load(const brj_model_t *m, const char *path, const char *home,
                           const char *hostname, brj_buttons_conf_t *c, char *err, size_t errlen) {
  brj_buttons_conf_default(c, home, hostname);
  FILE *fp = fopen(path, "r");
  if (!fp) {
    if (errno != ENOENT)
      return fail(err, errlen, "%s: %s", path, strerror(errno));
    return brj_buttons_conf_check(m, c, err, errlen);
  }

  brj_buttons_conf_t next = *c;
  char *line = NULL;
  size_t cap = 0, line_no = 0;
  ssize_t len;
  bool ok = true;
  while ((len = getline(&line, &cap, fp)) >= 0) {
    line_no++;
    if (memchr(line, '\0', len)) {
      ok = fail(err, errlen, "%s:%zu: embedded NUL", path, line_no);
      break;
    }
    if (len && line[len - 1] == '\n')
      line[--len] = '\0';
    if (len && line[len - 1] == '\r')
      line[--len] = '\0';
    if (!len || line[0] == '#')
      continue;
    char *value = strchr(line, '=');
    if (!value || value == line) {
      ok = fail(err, errlen, "%s:%zu: expected key=value", path, line_no);
      break;
    }
    *value++ = '\0';
    if (!set_value(&next, line, value, home, m)) {
      ok = fail(err, errlen, "%s:%zu: invalid value for %s", path, line_no, line);
      break;
    }
  }
  if (ok && !feof(fp))
    ok = fail(err, errlen, "%s: %s", path, strerror(errno));
  free(line);
  if (fclose(fp) != 0 && ok)
    ok = fail(err, errlen, "%s: %s", path, strerror(errno));
  if (!ok || !brj_buttons_conf_check(m, &next, err, errlen))
    return false;
  *c = next;
  return true;
}

static bool write_conf(FILE *fp, const brj_buttons_conf_t *c) {
  if (fprintf(fp, "enabled=%s\nlcd_name=%s\nfolder=%s\n",
              c->enabled ? "yes" : "no", c->lcd_name, c->folder) < 0)
    return false;
  for (int i = 0; i < BRJ_SKEY_FUNC_COUNT; i++) {
    const char *name = brj_skey_func_name(i);
    const brj_button_action_t *a = &c->action[i];
    if (fprintf(fp, "%s_source=%s\n%s_mode=%s\n%s_dpi=%d\n%s_format=%s\n%s_command=%s\n",
                name, sources[a->source], name, modes[a->mode], name, a->dpi,
                name, formats[a->format], name, a->command) < 0)
      return false;
  }
  return true;
}

bool brj_buttons_conf_save(const brj_buttons_conf_t *c, const char *path, char *err, size_t errlen) {
  if (!brj_buttons_conf_check(brj_model_j470dw(), c, err, errlen))
    return false;
  const char suffix[] = ".tmp.XXXXXX";
  size_t path_len = strlen(path);
  char *tmp = malloc(path_len + sizeof(suffix));
  if (!tmp)
    return fail(err, errlen, "%s: %s", path, strerror(errno));
  memcpy(tmp, path, path_len);
  memcpy(tmp + path_len, suffix, sizeof(suffix));

  int fd = mkstemp(tmp);
  bool ok = false;
  if (fd >= 0) {
    FILE *fp = fdopen(fd, "w");
    if (fp) {
      ok = fchmod(fd, S_IRUSR | S_IWUSR) == 0 && write_conf(fp, c) &&
           fflush(fp) == 0 && fsync(fd) == 0;
      int saved = errno;
      if (fclose(fp) != 0 && ok)
        ok = false;
      else if (!ok)
        errno = saved;
    } else {
      int saved = errno;
      close(fd);
      errno = saved;
    }
    if (ok)
      ok = rename(tmp, path) == 0;
  }
  if (!ok) {
    fail(err, errlen, "%s: %s", path, strerror(errno));
    if (fd >= 0)
      unlink(tmp);
  }
  free(tmp);
  return ok;
}
