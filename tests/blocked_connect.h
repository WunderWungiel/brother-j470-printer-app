// SPDX-License-Identifier: GPL-3.0-or-later
// Fill a loopback listener's accept queue so the next connect has to wait.
#ifndef BRJ_TEST_BLOCKED_CONNECT_H
#define BRJ_TEST_BLOCKED_CONNECT_H

#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

static int blocked_connect_listener(int *filler, int *port) {
  struct sockaddr_in addr = {.sin_family = AF_INET,
                             .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
  socklen_t len = sizeof addr;
  int fd = socket(AF_INET, SOCK_STREAM, 0);
  *filler = -1;
  if (fd < 0)
    return -1;
  if (bind(fd, (struct sockaddr *)&addr, len) == 0 && listen(fd, 0) == 0 &&
      getsockname(fd, (struct sockaddr *)&addr, &len) == 0) {
    *filler = socket(AF_INET, SOCK_STREAM, 0);
    if (*filler >= 0 && connect(*filler, (struct sockaddr *)&addr, len) == 0) {
      *port = ntohs(addr.sin_port);
      return fd;
    }
    if (*filler >= 0)
      close(*filler);
  }
  close(fd);
  return -1;
}

#endif
