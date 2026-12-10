// SPDX-License-Identifier: GPL-3.0-or-later
// PAPPL callbacks for driver listing and service startup.
#ifndef BRJ_SVC_SYSTEM_H
#define BRJ_SVC_SYSTEM_H

#include <pappl/pappl.h>

pappl_system_t *brj_cli_system_cb(int num_options, cups_option_t *options,
                                  void *data);

int brj_server_cb(const char *base_name, int num_options, cups_option_t *options,
                  int num_files, char **files, void *data);

#endif
