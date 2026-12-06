#include "test.h"
#include "webauth.h"

#define ALICE "Basic YWxpY2U6czNjcjN0"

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

RUN_TESTS()
