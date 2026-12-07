// Raw TCP for the HBP send (port 9100): connect with a timeout, full writes.
#ifndef BRJ_NET_H
#define BRJ_NET_H

#include <cups/http.h>
#include <stdbool.h>
#include <stddef.h>
#include <sys/types.h>

// Connects to host:port, trying every address the name resolves to, each
// within timeout_ms. Returns a connected, non-blocking socket, or -1 with
// errno set (EHOSTUNREACH when the name does not resolve).
int brj_net_connect(const char *host, int port, int timeout_ms);

// Print connections can stop waiting during DNS or TCP setup. Any outstanding
// attempt owns its address and closes its socket when it finishes. Returns
// -1/NULL with errno=ECANCELED on cancel. The caller owns a returned connection.
int brj_net_connect_cancelable(const char *host, int port, int timeout_ms,
                               bool (*canceled)(void *ctx), void *ctx);
http_t *brj_net_connect_ipp(const char *host, int port, int timeout_ms,
                            bool (*canceled)(void *ctx), void *ctx);

// Writes all len bytes. Fails with ETIMEDOUT when no byte could be written
// for timeout_ms. While the socket is not writable, canceled(ctx) (may be
// NULL) is polled about every 250 ms; when it returns true, fails with
// ECANCELED. false with errno set on any error. Never raises SIGPIPE.
bool brj_net_write_all(int fd, const void *buf, size_t len, int timeout_ms,
                       bool (*canceled)(void *ctx), void *ctx);

// Reads what is there (at most cap bytes), waiting up to timeout_ms for data.
// While waiting, canceled(ctx) (may be NULL) is polled about every 250 ms.
// Returns bytes read (>= 1), 0 on orderly close, -1 with errno (ETIMEDOUT,
// ECANCELED, other).
ssize_t brj_net_read_some(int fd, void *buf, size_t cap, int timeout_ms,
                          bool (*canceled)(void *ctx), void *ctx);

#endif
