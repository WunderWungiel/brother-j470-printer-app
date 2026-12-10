// SPDX-License-Identifier: GPL-3.0-or-later
// Manual check: query the real printer's status (read-only) and print it.
// Built only with -Dmanual=true. Usage: status_live [host] (default $BRJ_DEVICE_HOST)
#include <stdio.h>
#include <stdlib.h>
#include "status.h"

int main(int argc, char *argv[]) {
  const char *host = argc > 1 ? argv[1] : getenv("BRJ_DEVICE_HOST");
  if (!host || !*host) {
    fputs("usage: status_live <host> (or set BRJ_DEVICE_HOST)\n", stderr);
    return 2;
  }
  brj_status_t s;
  if (!brj_status_query(host, 631, "/ipp/print", 10000, &s)) {
    fprintf(stderr, "status_live: query to %s failed: %s\n", host,
            cupsLastErrorString());
    return 1;
  }
  printf("state=%d reasons=\"%s\" markers=%zu\n", (int)s.state, s.reasons,
         s.num_markers);
  for (size_t i = 0; i < s.num_markers; i++)
    printf("%-3s %-8s %-14s level=%d low=%d\n", s.markers[i].name,
           s.markers[i].color, s.markers[i].type, s.markers[i].level,
           s.markers[i].low_level);
  return 0;
}
