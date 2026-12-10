// SPDX-License-Identifier: GPL-3.0-or-later
#define _POSIX_C_SOURCE 200809L
#include "skey.h"

#include <arpa/inet.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const struct {
  const char *name, *wire;
  int app;
} funcs[] = {
  [BRJ_SKEY_IMAGE] = {"image", "IMAGE", 1},
  [BRJ_SKEY_OCR] = {"ocr", "OCR", 3},
  [BRJ_SKEY_EMAIL] = {"email", "EMAIL", 2},
  [BRJ_SKEY_FILE] = {"file", "FILE", 5}
};

const char *brj_skey_func_name(brj_skey_func_t f) {
  return (unsigned)f < BRJ_SKEY_FUNC_COUNT ? funcs[f].name : NULL;
}

bool brj_skey_func_parse(const char *name, brj_skey_func_t *f) {
  for (int i = 0; i < BRJ_SKEY_FUNC_COUNT; i++) {
    if (name && !strcmp(name, funcs[i].name)) {
      *f = i;
      return true;
    }
  }
  return false;
}

bool brj_skey_name_valid(const char *name) {
  if (!name || !*name || strlen(name) > 15)
    return false;
  for (; *name; name++) {
    unsigned char c = *name;
    if (c < 32 || c > 126 || c == '"' || c == ';' || c == '=')
      return false;
  }
  return true;
}

static size_t tlv_size(size_t len) {
  return len + (len < 128 ? 2 : len < 256 ? 3 : 4);
}

static uint8_t *put_header(uint8_t *out, uint8_t tag, size_t len) {
  *out++ = tag;
  if (len >= 256) {
    *out++ = 0x82;
    *out++ = len >> 8;
  } else if (len >= 128) {
    *out++ = 0x81;
  }
  *out++ = len;
  return out;
}

static uint8_t *put_tlv(uint8_t *out, uint8_t tag, const void *value, size_t len) {
  out = put_header(out, tag, len);
  memcpy(out, value, len);
  return out + len;
}

size_t brj_skey_build_registration(uint8_t *buf, size_t cap, const char *user,
    const char *host_ip, int event_port, int32_t request_id, const char *community,
    int duration) {
  struct in_addr ip;
  if (!buf || !community || !brj_skey_name_valid(user) || !host_ip ||
      inet_pton(AF_INET, host_ip, &ip) != 1 || event_port < 1 ||
      event_port > UINT16_MAX || duration < 1)
    return 0;

  static const uint8_t oid[] = {
    0x2b, 6, 1, 4, 1, 0x93, 3, 2, 3, 9, 2, 11, 1, 1, 0
  };
  uint8_t bindings[BRJ_SKEY_FUNC_COUNT * 184], *end = bindings;
  for (int i = 0; i < BRJ_SKEY_FUNC_COUNT; i++) {
    char value[160];
    int n = snprintf(value, sizeof(value),
        "TYPE=BR;BUTTON=SCAN;USER=\"%s\";FUNC=%s;HOST=%s:%d;APPNUM=%d;DURATION=%d;BRID=;",
        user, funcs[i].wire, host_ip, event_port, funcs[i].app, duration);
    if (n < 0 || (size_t)n >= sizeof(value))
      return 0;
    end = put_header(end, 0x30, tlv_size(sizeof(oid)) + tlv_size(n));
    end = put_tlv(end, 0x06, oid, sizeof(oid));
    end = put_tlv(end, 0x04, value, n);
  }

  uint32_t id = (uint32_t)request_id;
  uint8_t bytes[] = {id >> 24, id >> 16, id >> 8, id};
  size_t first = 0;
  while (first < sizeof(bytes) - 1 &&
         ((bytes[first] == 0 && bytes[first + 1] < 128) ||
          (bytes[first] == 255 && bytes[first + 1] >= 128)))
    first++;

  size_t id_len = sizeof(bytes) - first, bindings_len = end - bindings;
  size_t community_len = strlen(community);
  if (community_len > UINT16_MAX)
    return 0;
  size_t pdu_len = tlv_size(id_len) + 6 + tlv_size(bindings_len);
  size_t msg_len = 3 + tlv_size(community_len) + tlv_size(pdu_len);
  if (msg_len > UINT16_MAX || tlv_size(msg_len) > cap)
    return 0;

  const uint8_t zero = 0;
  uint8_t *out = put_header(buf, 0x30, msg_len);
  out = put_tlv(out, 0x02, &zero, 1);
  out = put_tlv(out, 0x04, community, community_len);
  out = put_header(out, 0xa3, pdu_len);
  out = put_tlv(out, 0x02, bytes + first, id_len);
  out = put_tlv(out, 0x02, &zero, 1);
  out = put_tlv(out, 0x02, &zero, 1);
  return put_tlv(out, 0x30, bindings, bindings_len) - buf;
}

typedef struct { const uint8_t *data; size_t len; } ber_reader_t;

// A negative tag accepts any single-octet tag.
static bool take_tlv(ber_reader_t *r, int tag, ber_reader_t *value) {
  if (r->len < 2 || (tag >= 0 && r->data[0] != tag) || (r->data[0] & 31) == 31)
    return false;
  size_t n = r->data[1], header = 2;
  if (n >= 128) {
    size_t count = n & 127;
    if (count == 0 || count > 2 || count > r->len - header)
      return false;
    n = 0;
    while (count--)
      n = (n << 8) | r->data[header++];
  }
  if (n > r->len - header)
    return false;
  *value = (ber_reader_t){r->data + header, n};
  r->data += header + n;
  r->len -= header + n;
  return true;
}

static bool take_int(ber_reader_t *r, int32_t *out) {
  ber_reader_t value;
  if (!take_tlv(r, 0x02, &value) || !value.len || value.len > 4)
    return false;
  int64_t n = value.data[0] & 128 ? -1 : 0;
  for (size_t i = 0; i < value.len; i++)
    n = n * 256 + value.data[i];
  *out = n;
  return true;
}

bool brj_skey_parse_response(const uint8_t *buf, size_t len, int32_t *request_id,
                             int *error_status) {
  ber_reader_t input = {buf, len}, msg, pdu, bindings, entry, value;
  int32_t version, id, status, index;
  if (!buf || !take_tlv(&input, 0x30, &msg) || input.len ||
      !take_int(&msg, &version) || version != 0 ||
      !take_tlv(&msg, 0x04, &value) || !take_tlv(&msg, 0xa2, &pdu) || msg.len ||
      !take_int(&pdu, &id) || !take_int(&pdu, &status) || status < 0 ||
      !take_int(&pdu, &index) || index < 0 ||
      !take_tlv(&pdu, 0x30, &bindings) || pdu.len)
    return false;
  while (bindings.len) {
    if (!take_tlv(&bindings, 0x30, &entry) || !take_tlv(&entry, 0x06, &value) ||
        !value.len || !take_tlv(&entry, -1, &value) || entry.len)
      return false;
  }
  *request_id = id;
  *error_status = status;
  return true;
}

static long event_seq(const char *s) {
  if (*s < '0' || *s > '9')
    return -1;
  errno = 0;
  char *end;
  long n = strtol(s, &end, 10);
  return errno || *end ? -1 : n;
}

bool brj_skey_parse_event(const uint8_t *buf, size_t len, brj_skey_event_t *ev) {
  if (!buf || !ev || len < 5 || len > 254 || buf[0] != 2 || buf[1] != 0 ||
      buf[2] != len + 1 || buf[3] != '0')
    return false;
  char body[251];
  for (size_t i = 4; i < len; i++) {
    if (buf[i] < 32 || buf[i] > 126)
      return false;
    body[i - 4] = buf[i];
  }
  body[len - 4] = '\0';

  brj_skey_event_t parsed = {.func = BRJ_SKEY_FUNC_COUNT, .seq = -1};
  bool type = false, button = false;
  char *save;
  for (char *key = strtok_r(body, ";", &save); key; key = strtok_r(NULL, ";", &save)) {
    char *value = strchr(key, '=');
    if (!value)
      return false;
    *value++ = '\0';
    if (!strcmp(key, "TYPE")) {
      if (type || strcmp(value, "BR"))
        return false;
      type = true;
    } else if (!strcmp(key, "BUTTON")) {
      if (button || strcmp(value, "SCAN"))
        return false;
      button = true;
    } else if (!strcmp(key, "USER")) {
      size_t n = strlen(value);
      if (parsed.user[0] || n < 3 || value[0] != '"' || value[n - 1] != '"')
        return false;
      value[n - 1] = '\0';
      if (!brj_skey_name_valid(value + 1))
        return false;
      strcpy(parsed.user, value + 1);
    } else if (!strcmp(key, "FUNC")) {
      if (parsed.func != BRJ_SKEY_FUNC_COUNT)
        return false;
      for (int i = 0; i < BRJ_SKEY_FUNC_COUNT; i++)
        if (!strcmp(value, funcs[i].wire))
          parsed.func = i;
      if (parsed.func == BRJ_SKEY_FUNC_COUNT)
        return false;
    } else if (!strcmp(key, "SEQ")) {
      parsed.seq = event_seq(value);
    }
  }
  if (!type || !button || !parsed.user[0] || parsed.func == BRJ_SKEY_FUNC_COUNT)
    return false;
  *ev = parsed;
  return true;
}

bool brj_skey_dedup_fresh(brj_skey_dedup_t *d, uint32_t ip, uint16_t port, long seq,
                          int64_t now_ms, int window_ms) {
  const unsigned size = sizeof(d->seen) / sizeof(*d->seen);
  unsigned count = d->next < size ? d->next : size;
  for (unsigned i = 0; i < count; i++) {
    const brj_skey_seen_t *s = &d->seen[i];
    if (s->ip == ip && s->port == port && s->seq == seq && window_ms > 0 &&
        now_ms >= s->at_ms && (uint64_t)now_ms - (uint64_t)s->at_ms < (uint64_t)window_ms)
      return false;
  }
  d->seen[d->next % size] = (brj_skey_seen_t){ip, port, seq, now_ms};
  // Keep the index in the second lap once every slot has been written.
  if (++d->next == 2 * size)
    d->next = size;
  return true;
}
