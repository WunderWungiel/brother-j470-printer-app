// PAPPL system callback.
#include "system.h"

#include "driver.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define DEFAULT_IPP_PORT 631
#define DEFAULT_RAW_PORT 9100
#define DEFAULT_LISTEN_PORT 8631

static char state_file[1024];

static bool save_state(pappl_system_t *system, void *data) {
  return papplSystemSaveState(system, data);
}

static const char *env_or(const char *name, const char *dflt) {
  const char *v = getenv(name);
  return v && *v ? v : dflt;
}

static int env_int(const char *name, int dflt) {
  const char *v = getenv(name);
  if (!v || !*v)
    return dflt;
  char *end;
  long n = strtol(v, &end, 10);
  return *end || n <= 0 || n > 65535 ? dflt : (int)n;
}

// mkdir -p.
static bool make_dirs(const char *path) {
  char buf[1024];
  if (snprintf(buf, sizeof(buf), "%s", path) >= (int)sizeof(buf))
    return false;
  for (char *s = buf + 1; *s; s++) {
    if (*s == '/') {
      *s = '\0';
      if (mkdir(buf, 0700) && errno != EEXIST)
        return false;
      *s = '/';
    }
  }
  return !mkdir(buf, 0700) || errno == EEXIST;
}

// $<override>, else $<xdg>/brother-j470<suffix>, else ~/<fallback>/brother-j470<suffix>.
static void pick_dir(char *buf, size_t len, const char *override,
                     const char *xdg, const char *fallback, const char *suffix) {
  const char *v = getenv(override);
  if (v && *v) {
    snprintf(buf, len, "%s", v);
    return;
  }
  v = getenv(xdg);
  if (v && *v)
    snprintf(buf, len, "%s/brother-j470%s", v, suffix);
  else
    snprintf(buf, len, "%s/%s/brother-j470%s", env_or("HOME", "/tmp"),
             fallback, suffix);
}

// Deletes spool files left by a killed service.
static void sweep_spool(const char *dir) {
  DIR *d = opendir(dir);
  if (!d)
    return;
  struct dirent *e;
  while ((e = readdir(d))) {
    if (strncmp(e->d_name, "brj-job-", 8) != 0)
      continue;
    char path[2048];
    if (snprintf(path, sizeof(path), "%s/%s", dir, e->d_name) < (int)sizeof(path))
      unlink(path);
  }
  closedir(d);
}

static pappl_loglevel_t parse_loglevel(const char *s) {
  if (!s) return PAPPL_LOGLEVEL_INFO;
  if (!strcmp(s, "debug")) return PAPPL_LOGLEVEL_DEBUG;
  if (!strcmp(s, "warn")) return PAPPL_LOGLEVEL_WARN;
  if (!strcmp(s, "error")) return PAPPL_LOGLEVEL_ERROR;
  if (!strcmp(s, "fatal")) return PAPPL_LOGLEVEL_FATAL;
  return PAPPL_LOGLEVEL_INFO;
}

pappl_system_t *brj_system_cb(int num_options, cups_option_t *options,
                              void *data) {
  (void)data;
  char state_dir[900], spool_dir[900], jobs_dir[1024];
  pick_dir(state_dir, sizeof(state_dir), "BRJ_STATE_DIR", "XDG_STATE_HOME",
           ".local/state", "");
  pick_dir(spool_dir, sizeof(spool_dir), "BRJ_SPOOL_DIR", "XDG_CACHE_HOME",
           ".cache", "/spool");
  // PAPPL keeps its own job files apart from libbrj's spools.
  snprintf(jobs_dir, sizeof(jobs_dir), "%s/jobs", spool_dir);
  snprintf(brj_passthru_spool_dir, sizeof(brj_passthru_spool_dir),
           "%s/passthru", spool_dir);
  snprintf(brj_hbp_spool_dir, sizeof(brj_hbp_spool_dir), "%s/hbp", spool_dir);
  snprintf(state_file, sizeof(state_file), "%s/state.conf", state_dir);
  if (!make_dirs(state_dir) || !make_dirs(jobs_dir) ||
      !make_dirs(brj_passthru_spool_dir) || !make_dirs(brj_hbp_spool_dir)) {
    fprintf(stderr, "brother-j470: cannot create %s or %s: %s\n", state_dir,
            spool_dir, strerror(errno));
    return NULL;
  }

  const char *logfile = cupsGetOption("log-file", num_options, options);
  pappl_loglevel_t loglevel =
    parse_loglevel(cupsGetOption("log-level", num_options, options));
  int port = env_int("BRJ_LISTEN_PORT", DEFAULT_LISTEN_PORT);
  // No default: every printer has its own name (BRW<MAC>.local).
  brj_device_host = env_or("BRJ_DEVICE_HOST", NULL);
  int device_port = env_int("BRJ_DEVICE_IPP_PORT", DEFAULT_IPP_PORT);
  brj_raw_port = env_int("BRJ_DEVICE_RAW_PORT", DEFAULT_RAW_PORT);

  pappl_system_t *system = papplSystemCreate(
    PAPPL_SOPTIONS_MULTI_QUEUE | PAPPL_SOPTIONS_WEB_INTERFACE,
    "Brother MFC-J470DW", port, "_print,_universal", jobs_dir,
    logfile ? logfile : "-", loglevel, NULL, false);
  if (!system)
    return NULL;
  if (!papplSystemAddListeners(system, "localhost")) {
    papplLog(system, PAPPL_LOGLEVEL_FATAL,
             "Unable to listen on localhost:%d.", port);
    papplSystemDelete(system);
    return NULL;
  }
  // Only after the port is ours, so a second instance cannot delete the
  // files of a running one.
  sweep_spool(brj_passthru_spool_dir);
  sweep_spool(brj_hbp_spool_dir);

  brj_device_register_scheme();
  papplSystemSetPrinterDrivers(system, 1, brj_drivers, brj_autoadd_cb, NULL,
                               brj_driver_cb, NULL);
  papplSystemSetFooterHTML(system, "Brother MFC-J470DW printer application");
  pappl_version_t version = { .name = "brother-j470", .sversion = VERSION };
  papplSystemSetVersions(system, 1, &version);

  bool created = false;
  if (!papplSystemLoadState(system, state_file) ||
      papplSystemGetNextPrinterID(system) == 1) {
    if (!brj_device_host) {
      papplLog(system, PAPPL_LOGLEVEL_FATAL,
               "No printer configured: set BRJ_DEVICE_HOST to the printer's "
               "hostname (e.g. BRWxxxxxxxxxxxx.local).");
      papplSystemDelete(system);
      return NULL;
    }
    char uri[1024];
    brj_device_uri(uri, sizeof(uri), brj_device_host, device_port);
    pappl_printer_t *printer =
      papplPrinterCreate(system, 0, "MFC-J470DW", BRJ_DRIVER_NAME,
                         brj_drivers[0].device_id, uri);
    if (!printer) {
      papplLog(system, PAPPL_LOGLEVEL_FATAL, "Unable to create printer: %s",
               strerror(errno));
      papplSystemDelete(system);
      return NULL;
    }
    papplSystemSetDefaultPrinterID(system, papplPrinterGetID(printer));
    created = true;
  }
  papplSystemSetSaveCallback(system, save_state, state_file);
  // PAPPL only saves on changes made while running, so a printer created
  // here would otherwise keep following BRJ_DEVICE_* until the first edit.
  if (created && !papplSystemSaveState(system, state_file))
    papplLog(system, PAPPL_LOGLEVEL_WARN, "Unable to save state to '%s'.",
             state_file);
  papplSystemAddTimerCallback(system, time(NULL), BRJ_STATUS_TICK,
                              brj_status_timer_cb, NULL);
  return system;
}
