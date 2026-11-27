// PAPPL system callback: listener, state and spool directories, the
// default printer and the status timer.
#ifndef BRJ_SVC_SYSTEM_H
#define BRJ_SVC_SYSTEM_H

#include <pappl/pappl.h>

pappl_system_t *brj_system_cb(int num_options, cups_option_t *options,
                              void *data);

#endif
