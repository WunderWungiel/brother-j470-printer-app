// SPDX-License-Identifier: GPL-3.0-or-later
#define _POSIX_C_SOURCE 200809L
#include "buttons_web.h"

#include "webauth.h"

#include <pthread.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

struct brj_buttons_web_s {
  pthread_mutex_t mutex;
  brj_buttons_t *buttons;
  const brj_model_t *model;
  brj_buttons_conf_t conf;
  char *path, *home, *pam_service, *owner;
  int event_port;
};

static const char path[] = "/buttons";

typedef struct {
  const char *value, *label;
} option_t;

static const option_t sources[] = {
  [BRJ_SCAN_SRC_AUTO] = {"auto", "Automatic"},
  [BRJ_SCAN_SRC_FLATBED] = {"glass", "Glass"},
  [BRJ_SCAN_SRC_ADF] = {"feeder", "Feeder"}
};
static const option_t modes[] = {
  [BRJ_SCAN_COLOR] = {"color", "Color"},
  [BRJ_SCAN_GRAY] = {"gray", "Grayscale"},
  [BRJ_SCAN_LINEART] = {"lineart", "Line art"}
};
static const option_t formats[] = {
  [BRJ_OUT_PNG] = {"png", "PNG"},
  [BRJ_OUT_JPEG] = {"jpeg", "JPEG"}
};

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

static void input(pappl_client_t *client, const char *name, const char *label,
                  const char *value, size_t max_length) {
  papplClientHTMLPrintf(client,
      "<p><label>%s <input type=\"text\" name=\"%s\" maxlength=\"%lu\" value=\"",
      label, name, (unsigned long)max_length);
  papplClientHTMLEscape(client, value, 0);
  papplClientHTMLPuts(client, "\"></label></p>\n");
}

static void select_options(pappl_client_t *client, const char *func, const char *key,
                           const char *title, const option_t *options, size_t count,
                           size_t selected) {
  papplClientHTMLPrintf(client, "<p><label>%s <select name=\"%s_%s\">\n", title, func, key);
  for (size_t i = 0; i < count; i++) {
    if (options[i].value)
      papplClientHTMLPrintf(client, "<option value=\"%s\"%s>%s</option>\n",
          options[i].value, i == selected ? " selected" : "", options[i].label);
  }
  papplClientHTMLPuts(client, "</select></label></p>\n");
}

static void action_form(pappl_client_t *client, const brj_scan_caps_t *caps,
                        brj_skey_func_t button, const brj_button_action_t *action) {
  static const char *const labels[] = {
    [BRJ_SKEY_IMAGE] = "Image", [BRJ_SKEY_OCR] = "OCR", [BRJ_SKEY_EMAIL] = "E-mail",
    [BRJ_SKEY_FILE] = "File"
  };
  const char *func = brj_skey_func_name(button);
  papplClientHTMLPrintf(client, "<fieldset><legend>%s</legend>\n", labels[button]);
  select_options(client, func, "source", "Source", sources, COUNT(sources), action->source);
  select_options(client, func, "mode", "Mode", modes, COUNT(modes), action->mode);
  papplClientHTMLPrintf(client, "<p><label>Resolution <select name=\"%s_dpi\">\n", func);
  for (size_t i = 0; i < caps->num_resolutions; i++) {
    int dpi = caps->resolutions[i];
    papplClientHTMLPrintf(client, "<option value=\"%d\"%s>%d dpi</option>\n", dpi,
                          dpi == action->dpi ? " selected" : "", dpi);
  }
  papplClientHTMLPuts(client, "</select></label></p>\n");
  select_options(client, func, "format", "Format", formats, COUNT(formats), action->format);
  char key[24];
  snprintf(key, sizeof(key), "%s_command", func);
  input(client, key, "Command", action->command, sizeof(action->command) - 1);
  papplClientHTMLPuts(client, "</fieldset>\n");
}

static void display_time(time_t t, char text[32]) {
  struct tm local;
  if (!t || !localtime_r(&t, &local) || !strftime(text, 32, "%Y-%m-%d %H:%M:%S", &local))
    strcpy(text, "Never");
}

static void status_html(pappl_client_t *client, const brj_buttons_state_t *state, int port) {
  static const char *const registration[] = {
    [BRJ_REG_OFF] = "Off", [BRJ_REG_PENDING] = "Pending", [BRJ_REG_OK] = "Registered",
    [BRJ_REG_NO_REPLY] = "No reply", [BRJ_REG_ERROR] = "Registration error",
    [BRJ_REG_NO_HOST] = "Device host unavailable"
  };
  if (state->listening) {
    papplClientHTMLPrintf(client, "<p>Listening on UDP %d</p>\n", port);
  } else if (*state->listen_error) {
    papplClientHTMLPuts(client, "<p>Not listening: ");
    papplClientHTMLEscape(client, state->listen_error, 0);
    papplClientHTMLPuts(client, "</p>\n");
  } else {
    papplClientHTMLPrintf(client, "<p>Not listening on UDP %d</p>\n", port);
  }

  char when[32];
  display_time(state->reg_time, when);
  papplClientHTMLPrintf(client,
      "<dl><dt>Registration</dt><dd>%s", registration[state->reg]);
  if (state->reg_error_status)
    papplClientHTMLPrintf(client, " (SNMP error %d)", state->reg_error_status);
  papplClientHTMLPrintf(client,
      "</dd><dt>Device IP</dt><dd>%s</dd><dt>Local IP</dt><dd>%s</dd>"
      "<dt>Last registration</dt><dd>%s</dd><dt>Last press</dt><dd>",
      *state->device_ip ? state->device_ip : "Unknown",
      *state->local_ip ? state->local_ip : "Unknown", when);
  if (!state->press_seen) {
    papplClientHTMLPuts(client, "None");
  } else {
    display_time(state->last_press, when);
    papplClientHTMLPrintf(client, "%s at %s. %s", brj_skey_func_name(state->last_func),
                          when, state->scanning ? "Scanning" :
                          brj_scan_result_str(state->last_result));
    if (!state->scanning) {
      papplClientHTMLPrintf(client, " (%d page(s))", state->last_pages);
      if (*state->last_error) {
        papplClientHTMLPuts(client, ". ");
        papplClientHTMLEscape(client, state->last_error, 0);
      }
    }
  }
  papplClientHTMLPuts(client, "</dd></dl>\n");
}

static bool apply_form(brj_buttons_web_t *web, int count, cups_option_t *form,
                       char *message, size_t size) {
  brj_buttons_conf_t next = web->conf;
  next.enabled = cupsGetOption("enabled", count, form) != NULL;
  for (int i = 0; i < count; i++) {
    const char *key = form[i].name;
    if (!strcasecmp(key, "enabled") || !strcasecmp(key, "session"))
      continue;
    if (!brj_buttons_conf_set(&next, key, form[i].value, web->home, message, size))
      return false;
  }
  if (!brj_buttons_conf_check(web->model, &next, message, size) ||
      !brj_buttons_conf_save(&next, web->path, message, size))
    return false;
  web->conf = next;
  brj_buttons_set_conf(web->buttons, &next);
  return true;
}

static bool forbidden(pappl_client_t *client, const char *owner) {
  // Send a fixed-length reply while the rejected POST body is still unread.
  char message[1024];
  snprintf(message, sizeof(message), "Only %s can change scan-button settings.\n", owner);
  size_t len = strlen(message);
  if (papplClientRespond(client, HTTP_STATUS_FORBIDDEN, NULL, "text/plain", 0, len)) {
    http_t *http = papplClientGetHTTP(client);
    httpWrite2(http, message, len);
    httpFlushWrite(http);
  }
  return false;
}

static bool buttons_page(pappl_client_t *client, void *data) {
  brj_buttons_web_t *web = data;
  bool post = papplClientGetMethod(client) == HTTP_STATE_POST;
  int count = 0;
  cups_option_t *form = NULL;
  char message[256] = "";
  http_status_t status = HTTP_STATUS_OK;
  if (post) {
    http_t *http = papplClientGetHTTP(client);
    if (web->pam_service) {
      brj_auth_result_t auth = brj_webauth_check(httpGetField(http, HTTP_FIELD_AUTHORIZATION),
                                                web->owner, web->pam_service);
      if (auth == BRJ_AUTH_FORBIDDEN)
        return forbidden(client, web->owner);
      if (auth != BRJ_AUTH_OK) {
        papplClientRespond(client, HTTP_STATUS_UNAUTHORIZED, NULL, NULL, 0, 0);
        return false;
      }
    }
    if (!strcmp(httpGetField(http, HTTP_FIELD_CONTENT_TYPE), "application/x-www-form-urlencoded"))
      count = papplClientGetForm(client, &form);
    if (!count || !papplClientIsValidForm(client, count, form)) {
      strcpy(message, "Invalid form submission.");
      status = HTTP_STATUS_BAD_REQUEST;
    }
  }

  brj_buttons_conf_t conf;
  brj_buttons_state_t state;
  pthread_mutex_lock(&web->mutex);
  if (!web->buttons) {
    pthread_mutex_unlock(&web->mutex);
    cupsFreeOptions(count, form);
    return papplClientRespond(client, HTTP_STATUS_SERVICE_UNAVAILABLE, NULL, NULL, 0, 0);
  }
  if (post && status == HTTP_STATUS_OK && apply_form(web, count, form, message, sizeof(message)))
    strcpy(message, "Saved.");
  conf = web->conf;
  brj_buttons_get_state(web->buttons, &state);
  pthread_mutex_unlock(&web->mutex);
  cupsFreeOptions(count, form);

  if (!papplClientRespond(client, status, NULL, "text/html", 0, 0))
    return false;
  papplClientHTMLHeader(client, "Scan buttons", 0);
  papplClientHTMLPuts(client, "<main class=\"body\"><h1>Scan buttons</h1>\n");
  if (*message) {
    papplClientHTMLPuts(client, "<p role=\"status\">");
    papplClientHTMLEscape(client, message, 0);
    papplClientHTMLPuts(client, "</p>\n");
  }
  status_html(client, &state, web->event_port);
  papplClientHTMLStartForm(client, path, false);
  papplClientHTMLPrintf(client,
      "<p><label><input type=\"checkbox\" name=\"enabled\" value=\"yes\"%s> Enabled</label></p>\n",
      conf.enabled ? " checked" : "");
  input(client, "lcd_name", "LCD name", conf.lcd_name, sizeof(conf.lcd_name) - 1);
  input(client, "folder", "Output folder", conf.folder, sizeof(conf.folder) - 1);
  for (int i = 0; i < BRJ_SKEY_FUNC_COUNT; i++)
    action_form(client, web->model->scan, i, &conf.action[i]);
  papplClientHTMLPuts(client, "<p><button type=\"submit\">Save</button></p></form></main>\n");
  papplClientHTMLFooter(client);
  return true;
}

static void free_web(brj_buttons_web_t *web) {
  pthread_mutex_destroy(&web->mutex);
  free(web->path);
  free(web->home);
  free(web->pam_service);
  free(web->owner);
  free(web);
}

brj_buttons_web_t *brj_buttons_web_add(pappl_system_t *system, brj_buttons_t *buttons,
    const brj_model_t *model, const brj_buttons_conf_t *conf, const char *conf_path,
    const char *home, int event_port, const char *pam_service) {
  brj_buttons_web_t *web = calloc(1, sizeof(*web));
  if (!web)
    return NULL;
  if (pthread_mutex_init(&web->mutex, NULL)) {
    free(web);
    return NULL;
  }
  web->buttons = buttons;
  web->model = model;
  web->conf = *conf;
  web->path = strdup(conf_path);
  web->home = strdup(home);
  web->event_port = event_port;
  if (pam_service) {
    struct passwd entry, *owner = NULL;
    char buffer[16384];
    web->pam_service = strdup(pam_service);
    if (!getpwuid_r(geteuid(), &entry, buffer, sizeof(buffer), &owner) && owner)
      web->owner = strdup(owner->pw_name);
  }
  if (!web->path || !web->home || (pam_service && (!web->pam_service || !web->owner))) {
    free_web(web);
    return NULL;
  }
  papplSystemAddResourceCallback(system, path, "text/html", buttons_page, web);
  papplSystemAddLink(system, "Scan buttons", path, PAPPL_LOPTIONS_NAVIGATION);
  return web;
}

void brj_buttons_web_detach(brj_buttons_web_t *web) {
  if (web) {
    pthread_mutex_lock(&web->mutex);
    web->buttons = NULL;
    pthread_mutex_unlock(&web->mutex);
  }
}
