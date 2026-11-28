// Raw TCP for the HBP send (port 9100): connect with a timeout, full writes.
#ifndef BRJ_NET_H
#define BRJ_NET_H

#include <stdbool.h>
#include <stddef.h>

// Connects to host:port, trying every address the name resolves to, each
// within timeout_ms. Returns a connected, non-blocking socket, or -1 with
// errno set (EHOSTUNREACH when the name does not resolve).
int brj_net_connect(const char *host, int port, int timeout_ms);

// Writes all len bytes. Fails with ETIMEDOUT when no byte could be written
// for timeout_ms. While the socket is not writable, canceled(ctx) (may be
// NULL) is polled about every 250 ms; when it returns true, fails with
// ECANCELED. false with errno set on any error. Never raises SIGPIPE.
bool brj_net_write_all(int fd, const void *buf, size_t len, int timeout_ms,
                       bool (*canceled)(void *ctx), void *ctx);

#endif
