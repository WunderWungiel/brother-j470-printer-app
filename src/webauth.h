// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef BRJ_WEBAUTH_H
#define BRJ_WEBAUTH_H

#include <stdbool.h>
#include <stddef.h>

bool brj_basic_auth_user(const char *authorization, char *user, size_t len);
bool brj_webauth_owner_ok(const char *authorization, const char *owner);

typedef enum {
  BRJ_AUTH_OK, BRJ_AUTH_REQUIRED, BRJ_AUTH_FORBIDDEN
} brj_auth_result_t;

brj_auth_result_t brj_webauth_check(const char *authorization, const char *owner,
                                    const char *pam_service);
// As brj_webauth_check, but reads PAM service files from confdir (tests).
brj_auth_result_t brj_webauth_check_confdir(const char *authorization, const char *owner,
                                            const char *pam_service, const char *confdir);

#endif
