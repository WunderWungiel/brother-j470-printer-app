// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef BRJ_SKEY_H
#define BRJ_SKEY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
  BRJ_SKEY_IMAGE, BRJ_SKEY_OCR, BRJ_SKEY_EMAIL, BRJ_SKEY_FILE, BRJ_SKEY_FUNC_COUNT
} brj_skey_func_t;

const char *brj_skey_func_name(brj_skey_func_t f);
bool brj_skey_func_parse(const char *name, brj_skey_func_t *f);
bool brj_skey_name_valid(const char *name);

// SNMPv1 SetRequest with four varbinds. Returns 0 on invalid input or overflow.
size_t brj_skey_build_registration(uint8_t *buf, size_t cap, const char *user,
    const char *host_ip, int event_port, int32_t request_id, const char *community,
    int duration);
bool brj_skey_parse_response(const uint8_t *buf, size_t len, int32_t *request_id,
                             int *error_status);

typedef struct { brj_skey_func_t func; long seq; char user[16]; } brj_skey_event_t;
// SEQ is -1 if missing or invalid.
bool brj_skey_parse_event(const uint8_t *buf, size_t len, brj_skey_event_t *ev);

typedef struct { uint32_t ip; uint16_t port; long seq; int64_t at_ms; } brj_skey_seen_t;
typedef struct { brj_skey_seen_t seen[64]; unsigned next; } brj_skey_dedup_t;
// Zero-initialize the cache before use. Time is monotonic.
bool brj_skey_dedup_fresh(brj_skey_dedup_t *d, uint32_t ip, uint16_t port, long seq,
                          int64_t now_ms, int window_ms);

#endif
