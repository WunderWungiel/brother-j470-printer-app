#ifndef BRJ_BUTTONS_WEB_H
#define BRJ_BUTTONS_WEB_H

#include <pappl/pappl.h>

#include "buttons.h"

typedef struct brj_buttons_web_s brj_buttons_web_t;

brj_buttons_web_t *brj_buttons_web_add(pappl_system_t *system, brj_buttons_t *buttons,
    const brj_model_t *model, const brj_buttons_conf_t *conf, const char *conf_path,
    const char *home, int event_port, const char *pam_service);
// Disconnect callbacks from the button worker before stopping it.
void brj_buttons_web_detach(brj_buttons_web_t *web);
void brj_buttons_web_free(brj_buttons_web_t *web);

#endif
