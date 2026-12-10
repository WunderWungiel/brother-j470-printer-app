// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef BRJ_BUTTONS_CONF_H
#define BRJ_BUTTONS_CONF_H

#include "scan.h"
#include "scan_out.h"
#include "skey.h"

typedef struct {
  brj_scan_source_t source;
  brj_scan_mode_t mode;
  int dpi;
  brj_out_format_t format;
  char command[1024];
} brj_button_action_t;

typedef struct {
  bool enabled;
  char lcd_name[16];
  char folder[1024];
  brj_button_action_t action[BRJ_SKEY_FUNC_COUNT];
} brj_buttons_conf_t;

void brj_buttons_conf_default(brj_buttons_conf_t *c, const char *home, const char *hostname);
bool brj_buttons_conf_check(const brj_model_t *m, const brj_buttons_conf_t *c,
                            char *err, size_t errlen);
bool brj_buttons_conf_load(const brj_model_t *m, const char *path, const char *home,
                           const char *hostname, brj_buttons_conf_t *c, char *err, size_t errlen);
bool brj_buttons_conf_save(const brj_buttons_conf_t *c, const char *path, char *err, size_t errlen);
bool brj_buttons_conf_set(brj_buttons_conf_t *c, const char *key, const char *value,
                          const char *home, char *err, size_t errlen);

#endif
