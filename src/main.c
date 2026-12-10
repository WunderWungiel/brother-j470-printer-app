// SPDX-License-Identifier: GPL-3.0-or-later
// brother-j470: PAPPL printer application for the Brother MFC-J470DW.
#include "driver.h"
#include "system.h"

#ifndef VERSION
#define VERSION "0.0.0"
#endif

int main(int argc, char *argv[]) {
  return papplMainloop(argc, argv, VERSION,
                       "Brother MFC-J470DW printer application",
                       1, brj_drivers, brj_autoadd_cb, brj_driver_cb,
                       "server", brj_server_cb, brj_cli_system_cb, NULL, NULL);
}
