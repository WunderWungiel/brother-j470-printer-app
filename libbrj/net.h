// Raw TCP for the HBP send (port 9100): connect with a timeout, full writes.
#ifndef BRJ_NET_H
#define BRJ_NET_H

#include <stdbool.h>
#include <stddef.h>

// Connects to host:port, trying every address the name resolves to, each
// within timeout_ms. Returns a connected, non-blocking socket, or -1 with
// errno set (EHOSTUNREACH when the name does not resolve).
int brj_net_connect(const char *host, int port, int timeout_ms);

// Writes all len bytes, waiting at most timeout_ms each time the socket is
// not writable. false with errno set on error or timeout (ETIMEDOUT). Never
// raises SIGPIPE.
bool brj_net_write_all(int fd, const void *buf, size_t len, int timeout_ms);

#endif
