// SPDX-License-Identifier: GPL-3.0-or-later
#define _DEFAULT_SOURCE
#include "webauth.h"

#include <cups/http.h>
#include <security/pam_appl.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define BASIC_MAX 4096
#define CREDENTIAL_SIZE (BASIC_MAX / 4 * 3 + 1)

static char *decode_basic(const char *header, char decoded[CREDENTIAL_SIZE]) {
  if (!header || strncasecmp(header, "Basic ", 6))
    return NULL;
  const char *encoded = header + 6;
  encoded += strspn(encoded, " ");
  size_t len = strnlen(encoded, BASIC_MAX + 1);
  if (!len || len > BASIC_MAX || len % 4)
    return NULL;

  int bytes = CREDENTIAL_SIZE;
  if (!httpDecode64_2(decoded, &bytes, encoded))
    return NULL;

  // libcups tolerates invalid characters and trailing data. Require the
  // canonical encoding of exactly the bytes it decoded.
  char canonical[BASIC_MAX + 1];
  httpEncode64_2(canonical, sizeof(canonical), decoded, bytes);
  bool valid = !strcmp(canonical, encoded);
  explicit_bzero(canonical, sizeof(canonical));
  if (!valid)
    return NULL;
  for (int i = 0; i < bytes; i++)
    if ((unsigned char)decoded[i] < 32 || decoded[i] == 127)
      return NULL;

  char *colon = strchr(decoded, ':');
  if (!colon || colon == decoded)
    return NULL;
  *colon = '\0';
  return colon + 1;
}

bool brj_basic_auth_user(const char *authorization, char *user, size_t len) {
  char decoded[CREDENTIAL_SIZE];
  bool ok = decode_basic(authorization, decoded) && strlen(decoded) < len;
  if (ok)
    strcpy(user, decoded);
  explicit_bzero(decoded, sizeof(decoded));
  return ok;
}

bool brj_webauth_owner_ok(const char *authorization, const char *owner) {
  char user[CREDENTIAL_SIZE];
  return owner && brj_basic_auth_user(authorization, user, sizeof(user)) &&
         !strcmp(user, owner);
}

typedef struct {
  const char *user, *password;
} credentials_t;

static int converse(int count, const struct pam_message **messages,
                    struct pam_response **responses, void *data) {
  *responses = NULL;
  if (count < 1 || count > PAM_MAX_NUM_MSG)
    return PAM_CONV_ERR;
  const credentials_t *credentials = data;
  struct pam_response *reply = calloc((size_t)count, sizeof(*reply));
  if (!reply)
    return PAM_BUF_ERR;
  for (int i = 0; i < count; i++) {
    const char *value;
    switch (messages[i]->msg_style) {
    case PAM_PROMPT_ECHO_OFF: value = credentials->password; break;
    case PAM_PROMPT_ECHO_ON: value = credentials->user; break;
    case PAM_TEXT_INFO:
    case PAM_ERROR_MSG: continue;
    default: goto failed;
    }
    reply[i].resp = strdup(value);
    if (!reply[i].resp)
      goto failed;
  }
  *responses = reply;
  return PAM_SUCCESS;

failed:
  for (int i = 0; i < count; i++) {
    if (reply[i].resp)
      explicit_bzero(reply[i].resp, strlen(reply[i].resp));
    free(reply[i].resp);
  }
  free(reply);
  return PAM_CONV_ERR;
}

static bool authenticate(const char *service, const char *user, const char *password,
                         const char *confdir) {
  credentials_t credentials = {user, password};
  struct pam_conv conversation = {converse, &credentials};
  pam_handle_t *pam = NULL;
  int rc = confdir ? pam_start_confdir(service, user, &conversation, confdir, &pam)
                   : pam_start(service, user, &conversation, &pam);
  if (rc != PAM_SUCCESS)
    return false;
  rc = pam_authenticate(pam, PAM_DISALLOW_NULL_AUTHTOK);
  if (rc == PAM_SUCCESS)
    rc = pam_acct_mgmt(pam, PAM_DISALLOW_NULL_AUTHTOK);
  const void *authenticated = NULL;
  if (rc == PAM_SUCCESS)
    rc = pam_get_item(pam, PAM_USER, &authenticated);
  bool ok = rc == PAM_SUCCESS && authenticated && !strcmp(authenticated, user);
  pam_end(pam, rc);
  return ok;
}

brj_auth_result_t brj_webauth_check_confdir(const char *authorization, const char *owner,
                                            const char *pam_service, const char *confdir) {
  char decoded[CREDENTIAL_SIZE];
  const char *password = decode_basic(authorization, decoded);
  brj_auth_result_t result = BRJ_AUTH_REQUIRED;
  if (password && owner) {
    if (strcmp(decoded, owner))
      result = BRJ_AUTH_FORBIDDEN;
    else if (!pam_service)
      result = BRJ_AUTH_OK;
    else if (*password && authenticate(pam_service, owner, password, confdir))
      result = BRJ_AUTH_OK;
  }
  explicit_bzero(decoded, sizeof(decoded));
  return result;
}

brj_auth_result_t brj_webauth_check(const char *authorization, const char *owner,
                                    const char *pam_service) {
  return brj_webauth_check_confdir(authorization, owner, pam_service, NULL);
}
