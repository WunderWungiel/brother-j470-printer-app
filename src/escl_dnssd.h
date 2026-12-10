// SPDX-License-Identifier: GPL-3.0-or-later
// Advertise the local eSCL HTTP listener on Avahi's loopback interface.
#ifndef BRJ_ESCL_DNSSD_H
#define BRJ_ESCL_DNSSD_H

typedef struct brj_escl_dnssd_s brj_escl_dnssd_t;

// Returns NULL after logging a warning if the discovery poll cannot be set up.
// The poll handles Avahi and D-Bus availability asynchronously.
brj_escl_dnssd_t *brj_escl_dnssd_start(const char *name, int port, const char *uuid,
    int admin_port, const char *icon_path, void (*log)(void *, int, const char *),
    void *log_ctx);
void brj_escl_dnssd_stop(brj_escl_dnssd_t *d);

#endif
