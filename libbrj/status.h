// SPDX-License-Identifier: GPL-3.0-or-later
// Device status: query the printer's own IPP endpoint and parse printer
// state, state reasons and marker (ink) levels.
#ifndef BRJ_STATUS_H
#define BRJ_STATUS_H

#include <stdbool.h>
#include <stddef.h>
#include <cups/cups.h>

#define BRJ_MAX_MARKERS 8
typedef enum { BRJ_LEVEL_UNKNOWN = -1 } brj_level_special_t;

typedef struct brj_marker_s {
  char name[32];        // "M", "C", "Y", "BK"
  char color[16];       // "#FF00FF"
  char type[32];        // "inkCartridge"
  int  level;           // 0-100, or BRJ_LEVEL_UNKNOWN
  int  low_level;       // marker-low-levels value
} brj_marker_t;

typedef struct brj_status_s {
  ipp_pstate_t state;              // printer-state
  char reasons[512];               // comma-joined printer-state-reasons, "none" removed
  size_t num_markers;
  brj_marker_t markers[BRJ_MAX_MARKERS];
} brj_status_t;

// Fills *out from a Get-Printer-Attributes response. Returns false if the
// response has no printer-state. Extra markers beyond BRJ_MAX_MARKERS are
// dropped; levels outside 0-100 or missing become BRJ_LEVEL_UNKNOWN.
bool brj_status_parse(ipp_t *response, brj_status_t *out);

// Queries ipp://host:port/resource. Returns false on network/IPP error.
bool brj_status_query(const char *host, int port, const char *resource,
                      int timeout_ms, brj_status_t *out);

#endif
