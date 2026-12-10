// SPDX-License-Identifier: GPL-3.0-or-later
// Loopback HTTP transport for the eSCL job core.
#ifndef BRJ_ESCL_HTTP_H
#define BRJ_ESCL_HTTP_H

#include <stdbool.h>

typedef struct brj_escl_s brj_escl_t;
typedef struct brj_escl_http_s brj_escl_http_t;

bool brj_escl_host_ok(const char *host_field, const char *hostname);

// Copies the capabilities XML. The caller keeps core alive until stop returns.
brj_escl_http_t *brj_escl_http_start(brj_escl_t *core, int port, const char *hostname,
    const char *caps_xml, void (*log)(void *, int, const char *), void *log_ctx);
void brj_escl_http_stop(brj_escl_http_t *h);

#endif
