// SPDX-License-Identifier: GPL-3.0-or-later
// PAPPL driver for the MFC-J470DW: driver data from the libbrj model
// table, raster callbacks onto brj_hbp_* (native) or brj_passthru_*, and
// device status refresh.
#ifndef BRJ_SVC_DRIVER_H
#define BRJ_SVC_DRIVER_H

#include <pappl/pappl.h>

#define BRJ_DRIVER_NAME "brother_mfcj470dw"

// Device URI scheme of the printer. "brj-ipp://host:port/resource" names
// the device's own IPP endpoint; opening it is a no-op because both
// backends connect themselves (pass-through over IPP, native HBP to
// host:brj_raw_port).
#define BRJ_DEVICE_SCHEME "brj-ipp"

extern pappl_pr_driver_t brj_drivers[1];

// Where pass-through and native HBP jobs spool (set by system.c before any
// job runs).
extern char brj_passthru_spool_dir[1024];
extern char brj_hbp_spool_dir[1024];
// Where the printer's head data is kept between jobs.
extern char brj_state_dir[900];
// false: print without asking the printer for its head data.
extern bool brj_use_head_data;
// The device's raw print port; its host is the brj-ipp URI's host.
extern int brj_raw_port;
// How long a sent native job waits for the device to close; 0: libbrj's
// default (brj_hbp_cfg_t).
extern int brj_raw_close_timeout_ms;
// BRJ_DEVICE_HOST, or NULL when unset (set by system.c). Only used to
// create the printer and to list the device; jobs use the device URI.
extern const char *brj_device_host;

void brj_device_register_scheme(void);
// Formats "brj-ipp://host:port/ipp/print" into buf.
void brj_device_uri(char *buf, size_t bufsize, const char *host, int port);

// Splits a brj-ipp device URI into host, port and resource.
bool brj_device_split_uri(const char *uri, char *host, size_t hostlen,
                          int *port, char *resource, size_t reslen);

const char *brj_autoadd_cb(const char *device_info, const char *device_uri,
                           const char *device_id, void *data);
bool brj_driver_cb(pappl_system_t *system, const char *driver_name,
                   const char *device_uri, const char *device_id,
                   pappl_pr_driver_data_t *driver_data, ipp_t **driver_attrs,
                   void *data);

// How often each printer's device is queried, in seconds.
#define BRJ_STATUS_INTERVAL 30
// How often to run brj_status_timer_cb, in seconds. PAPPL 1.4.13 stops
// listening after each wake-up of its main loop until the next one, so this
// also bounds how long a new connection waits: keep it at the minimum.
#define BRJ_STATUS_TICK 1
// Timer callback: applies finished device queries to the printers'
// supplies and reasons, and every BRJ_STATUS_INTERVAL asks a background
// worker for new ones. Never blocks on the network; always returns true.
bool brj_status_timer_cb(pappl_system_t *system, void *data);

// Maps a comma-joined printer-state-reasons string onto PAPPL bits.
pappl_preason_t brj_reasons_to_pappl(const char *reasons);

#endif
