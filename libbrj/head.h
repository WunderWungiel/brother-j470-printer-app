// SPDX-License-Identifier: GPL-3.0-or-later
// Print head calibration: what the printer reports about its own nozzles and
// droplets, and the corrections Brother's Windows driver derives from it
// (docs/protocol/hbp.md §7.8).
#ifndef BRJ_HEAD_H
#define BRJ_HEAD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

#define BRJ_NOZZLES 210

typedef struct brj_head_s {
  // [table][K, C, M, Y][nozzle]; the last byte of each row is not a nozzle.
  uint8_t nozzle[3][4][BRJ_NOZZLES + 1];
  uint8_t ratio[8][16];
  uint8_t correction[9 * 85];
  uint16_t droplet[4]; // K, C, M, Y, thousandths
} brj_head_t;

// Fills h from the printer's replies, any order. false when an item is
// missing, has the wrong size or fails its checksum.
bool brj_head_parse(const char *replies, size_t len, brj_head_t *h);

// Asks the printer over its raw port. Sends PJL queries only: nothing is
// printed and no setting changes. raw (may be NULL) receives the malloc'd
// replies, for brj_head_save. timeout_ms bounds the whole exchange.
bool brj_head_query(const char *host, int port, int timeout_ms, brj_head_t *h,
                    char **raw, bool (*canceled)(void *ctx), void *ctx);

// Whether to ask host now, and what came of asking. A printer that failed to
// answer is left alone for ten minutes; a cancelled query doesn't count. Not
// thread-safe: the caller holds a lock.
bool brj_head_may_ask(const char *host, time_t now);
void brj_head_asked(const char *host, time_t now, bool ok, bool canceled);

// The replies as text, written with mode 0600 through a temporary file.
bool brj_head_save(const char *path, const char *raw);
bool brj_head_load(const char *path, brj_head_t *h);

// Dot weights per nozzle. row: the driver's entry for the paper and mode in
// the printer's correction data; plain paper has 0 (Draft and Normal) and 2
// (Photographic). sizes: 3 or 4. base and out: [K, C, M, Y][size-1].
void brj_head_levels(const brj_head_t *h, unsigned row, unsigned sizes,
                     const int16_t (*base)[4], int16_t out[BRJ_NOZZLES][4][4]);
#endif
