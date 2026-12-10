// SPDX-License-Identifier: GPL-3.0-or-later
#include "skey.h"
#include "test.h"

static const char REG_HEX[] =
  "308201f80201000408696e7465726e616ca38201e702021234020100020100308201d930"
  "75060f2b060104019303020309020b0101000462545950453d42523b425554544f4e3d53"
  "43414e3b555345523d2262726a74657374223b46554e433d494d4147453b484f53543d31"
  "39322e3136382e312e37393a35343932353b4150504e554d3d313b4455524154494f4e3d"
  "3336303b425249443d3b3073060f2b060104019303020309020b0101000460545950453d"
  "42523b425554544f4e3d5343414e3b555345523d2262726a74657374223b46554e433d4f"
  "43523b484f53543d3139322e3136382e312e37393a35343932353b4150504e554d3d333b"
  "4455524154494f4e3d3336303b425249443d3b3075060f2b060104019303020309020b01"
  "01000462545950453d42523b425554544f4e3d5343414e3b555345523d2262726a746573"
  "74223b46554e433d454d41494c3b484f53543d3139322e3136382e312e37393a35343932"
  "353b4150504e554d3d323b4455524154494f4e3d3336303b425249443d3b3074060f2b06"
  "0104019303020309020b0101000461545950453d42523b425554544f4e3d5343414e3b55"
  "5345523d2262726a74657374223b46554e433d46494c453b484f53543d3139322e313638"
  "2e312e37393a35343932353b4150504e554d3d353b4455524154494f4e3d3336303b4252"
  "49443d3b";

TEST(registration_matches_probe) {
  uint8_t buf[1024];
  size_t len = brj_skey_build_registration(buf, sizeof(buf), "brjtest",
      "192.168.1.79", 54925, 4660, "internal", 360);
  ASSERT_EQ_INT(strlen(REG_HEX), len * 2);
  char hex[sizeof(buf) * 2 + 1];
  for (size_t i = 0; i < len; i++)
    snprintf(hex + 2 * i, 3, "%02x", buf[i]);
  ASSERT_TRUE(!strcmp(hex, REG_HEX));
}

static size_t registration(const char *user, const char *ip, size_t cap) {
  uint8_t buf[1024];
  return brj_skey_build_registration(buf, cap, user, ip, 54925, 4660, "internal", 360);
}

TEST(registration_rejects_bad_name) {
  const char *bad[] = {"", "a\"b", "a;b", "a=b", "sixteen-chars-xx", "caf\xc3\xa9"};
  for (size_t i = 0; i < sizeof(bad) / sizeof(*bad); i++)
    ASSERT_EQ_INT(0, registration(bad[i], "192.168.1.79", 1024));
}

TEST(registration_rejects_non_ipv4) {
  ASSERT_EQ_INT(0, registration("brjtest", "BRW1.local", 1024));
  ASSERT_EQ_INT(0, registration("brjtest", "::1", 1024));
}

TEST(registration_overflow) {
  ASSERT_EQ_INT(0, registration("brjtest", "192.168.1.79", 50));
}

TEST(response_parses) {
  const uint8_t reply[] = {
    0x30, 0x22, 0x02, 1, 0, 0x04, 8, 'i','n','t','e','r','n','a','l',
    0xa2, 0x13, 0x02, 2, 0x12, 0x34, 0x02, 1, 0, 0x02, 1, 0,
    0x30, 7, 0x30, 5, 0x06, 1, 0x2b, 0x04, 0
  };
  int32_t id;
  int status;
  ASSERT_TRUE(brj_skey_parse_response(reply, sizeof(reply), &id, &status));
  ASSERT_EQ_INT(4660, id);
  ASSERT_EQ_INT(0, status);
  for (size_t len = 0; len < sizeof(reply); len++)
    ASSERT_TRUE(!brj_skey_parse_response(reply, len, &id, &status));
}

#define EVENT_TEXT "TYPE=BR;BUTTON=SCAN;USER=\"root\";FUNC=FILE;HOST=192.168.1.79:54925;" \
                   "APPNUM=5;P1=0;P2=0;P3=0;P4=0;REGID=18044;"

static bool parse_text(const char *body, brj_skey_event_t *ev) {
  uint8_t buf[256] = {2, 0, strlen(body) + 5, '0'};
  memcpy(buf + 4, body, strlen(body));
  return brj_skey_parse_event(buf, strlen(body) + 4, ev);
}

TEST(event_parses) {
  const uint8_t packet[] = "\x02\x00\x76\x30" EVENT_TEXT "SEQ=1;";
  brj_skey_event_t ev;
  ASSERT_TRUE(brj_skey_parse_event(packet, sizeof(packet) - 1, &ev));
  ASSERT_EQ_INT(BRJ_SKEY_FILE, ev.func);
  ASSERT_EQ_INT(1, ev.seq);
  ASSERT_TRUE(!strcmp("root", ev.user));
}

TEST(event_rejects) {
  uint8_t packet[] = "\x02\x00\x76\x30" EVENT_TEXT "SEQ=1;";
  brj_skey_event_t ev;
  packet[0] = 3;
  ASSERT_TRUE(!brj_skey_parse_event(packet, sizeof(packet) - 1, &ev));
  packet[0] = 2;
  packet[3] = '1';
  ASSERT_TRUE(!brj_skey_parse_event(packet, sizeof(packet) - 1, &ev));
  packet[3] = '0';
  ASSERT_TRUE(!brj_skey_parse_event(packet, 4, &ev));
  ASSERT_TRUE(!parse_text("TYPE=BR;BUTTON=FAX;USER=\"root\";FUNC=FILE;", &ev));
  ASSERT_TRUE(!parse_text("TYPE=BR;BUTTON=SCAN;USER=\"root\";FUNC=COPY;", &ev));
  ASSERT_TRUE(!parse_text(EVENT_TEXT "X=\xff;", &ev));
}

TEST(event_missing_seq) {
  brj_skey_event_t ev;
  ASSERT_TRUE(parse_text(EVENT_TEXT, &ev));
  ASSERT_EQ_INT(-1, ev.seq);
  ASSERT_TRUE(parse_text(EVENT_TEXT "SEQ=12x;", &ev));
  ASSERT_EQ_INT(-1, ev.seq);
}

TEST(dedup_drops_repeat_within_window) {
  brj_skey_dedup_t d = {0};
  ASSERT_TRUE(brj_skey_dedup_fresh(&d, 1, 2, 7, 0, 10000));
  ASSERT_TRUE(!brj_skey_dedup_fresh(&d, 1, 2, 7, 2000, 10000));
  ASSERT_TRUE(brj_skey_dedup_fresh(&d, 1, 2, 7, 12001, 10000));
  ASSERT_TRUE(brj_skey_dedup_fresh(&d, 1, 3, 7, 12001, 10000));
}

TEST(func_names_roundtrip) {
  brj_skey_func_t f;
  for (int i = 0; i < BRJ_SKEY_FUNC_COUNT; i++) {
    ASSERT_TRUE(brj_skey_func_parse(brj_skey_func_name(i), &f));
    ASSERT_EQ_INT(i, f);
  }
  ASSERT_TRUE(!brj_skey_func_parse("IMAGE", &f));
}

RUN_TESTS()
