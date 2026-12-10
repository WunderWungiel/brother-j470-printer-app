// SPDX-License-Identifier: GPL-3.0-or-later
#define _POSIX_C_SOURCE 200809L
#include "test.h"
#include "webauth.h"

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#define ALICE "Basic YWxpY2U6czNjcjN0"

static bool write_service(const char *dir, const char *name, const char *body) {
  char path[128];
  snprintf(path, sizeof(path), "%s/%s", dir, name);
  FILE *fp = fopen(path, "w");
  if (!fp)
    return false;
  bool ok = fputs(body, fp) >= 0;
  return fclose(fp) == 0 && ok;
}

static void remove_service(const char *dir, const char *name) {
  char path[128];
  snprintf(path, sizeof(path), "%s/%s", dir, name);
  unlink(path);
}

TEST(basic_user) {
  char user[32];
  ASSERT_TRUE(brj_basic_auth_user(ALICE, user, sizeof(user)));
  ASSERT_EQ_STR(user, "alice");
}

TEST(basic_colon_in_password) {
  char user[32];
  ASSERT_TRUE(brj_basic_auth_user("basic   YWxpY2U6YTpi", user, sizeof(user)));
  ASSERT_EQ_STR(user, "alice");
}

TEST(not_basic) {
  char user[32];
  ASSERT_TRUE(!brj_basic_auth_user("Bearer x", user, sizeof(user)));
}

TEST(bad_base64) {
  char user[32];
  ASSERT_TRUE(!brj_basic_auth_user("Basic !!!", user, sizeof(user)));
  ASSERT_TRUE(!brj_basic_auth_user(ALICE "!", user, sizeof(user)));
  ASSERT_TRUE(!brj_basic_auth_user("Basic YWxpY2U6=czNjcjN0", user, sizeof(user)));
  ASSERT_TRUE(!brj_basic_auth_user("Basic YTphYg=", user, sizeof(user)));
}

TEST(malformed_credentials) {
  char user[32];
  ASSERT_TRUE(!brj_basic_auth_user("Basic YWxpY2U=", user, sizeof(user)));
  ASSERT_TRUE(!brj_basic_auth_user("Basic OnBhc3M=", user, sizeof(user)));
  ASSERT_TRUE(!brj_basic_auth_user("Basic YWxpY2UAXDp4", user, sizeof(user)));
}

TEST(user_too_long) {
  char user[4];
  ASSERT_TRUE(!brj_basic_auth_user(ALICE, user, sizeof(user)));
}

TEST(owner_ok) {
  ASSERT_TRUE(brj_webauth_owner_ok(ALICE, "alice"));
  ASSERT_TRUE(!brj_webauth_owner_ok(ALICE, "alicex"));
  ASSERT_TRUE(!brj_webauth_owner_ok(NULL, "alice"));
  ASSERT_TRUE(!brj_webauth_owner_ok(ALICE, NULL));
}

TEST(wrong_user_forbidden) {
  const char *mallory = "Basic bWFsbG9yeTpwYXNz";
  ASSERT_TRUE(!brj_webauth_owner_ok(mallory, "alice"));
  ASSERT_EQ_INT(brj_webauth_check(mallory, "alice", "login"), BRJ_AUTH_FORBIDDEN);
}

TEST(pam_accepts_the_owners_password) {
  char dir[] = "/tmp/brj-pam-XXXXXX";
  ASSERT_TRUE(mkdtemp(dir));
  ASSERT_TRUE(write_service(dir, "brjpermit",
      "auth required pam_permit.so\naccount required pam_permit.so\n"));
  brj_auth_result_t result = brj_webauth_check_confdir(ALICE, "alice", "brjpermit", dir);
  remove_service(dir, "brjpermit");
  ASSERT_EQ_INT(rmdir(dir), 0);
  ASSERT_EQ_INT(result, BRJ_AUTH_OK);
}

TEST(pam_rejection_is_not_success) {
  char dir[] = "/tmp/brj-pam-XXXXXX";
  ASSERT_TRUE(mkdtemp(dir));
  ASSERT_TRUE(write_service(dir, "brjdeny",
      "auth required pam_deny.so\naccount required pam_permit.so\n"));
  brj_auth_result_t result = brj_webauth_check_confdir(ALICE, "alice", "brjdeny", dir);
  remove_service(dir, "brjdeny");
  ASSERT_EQ_INT(rmdir(dir), 0);
  ASSERT_TRUE(result != BRJ_AUTH_OK);
}

TEST(pam_is_skipped_without_a_service) {
  ASSERT_EQ_INT(brj_webauth_check(ALICE, "alice", NULL), BRJ_AUTH_OK);
}

RUN_TESTS()
