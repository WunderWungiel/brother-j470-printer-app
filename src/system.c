// PAPPL system callback.
#define _POSIX_C_SOURCE 200809L
#include "system.h"

#include "buttons_web.h"
#include "driver.h"
#include "escl.h"
#include "escl_dnssd.h"
#include "escl_http.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define DEFAULT_IPP_PORT 631
#define DEFAULT_RAW_PORT 9100
#define DEFAULT_LISTEN_PORT 8631
#define DEFAULT_ESCL_PORT 8632

#define STATE_DIR_SIZE 900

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

static void pick_state_dir(char *buf, size_t len) {
  pick_dir(buf, len, "BRJ_STATE_DIR", "XDG_STATE_HOME", ".local/state", "");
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

typedef struct {
  brj_escl_t *core;
  brj_escl_http_t *http;
  brj_escl_dnssd_t *dnssd;
  int spool_fd;
} scan_service_t;

static pappl_printer_t *default_printer(pappl_system_t *system) {
  return papplSystemFindPrinter(system, NULL, papplSystemGetDefaultPrinterID(system), NULL);
}

static bool scan_host(void *ctx, char *host, size_t len) {
  pappl_system_t *system = ctx;
  int port;
  char resource[1024];
  pappl_printer_t *printer = default_printer(system);
  return printer && brj_device_split_uri(papplPrinterGetDeviceURI(printer), host, len,
                                         &port, resource, sizeof(resource));
}

static void scan_log(void *ctx, int level, const char *message) {
  static const pappl_loglevel_t levels[] = {
    PAPPL_LOGLEVEL_DEBUG, PAPPL_LOGLEVEL_INFO, PAPPL_LOGLEVEL_WARN, PAPPL_LOGLEVEL_ERROR
  };
  papplLog(ctx, levels[level], "%s", message);
}

static void stop_scanner(scan_service_t *scan) {
  if (!scan)
    return;
  brj_escl_dnssd_stop(scan->dnssd);
  brj_escl_http_stop(scan->http);
  brj_escl_free(scan->core);
  if (scan->spool_fd >= 0)
    close(scan->spool_fd);
  free(scan);
}

static scan_service_t *start_scanner(pappl_system_t *system, const char *spool_dir) {
  if (!strcmp(env_or("BRJ_ESCL", "on"), "off"))
    return NULL;

  int port = env_int("BRJ_ESCL_PORT", DEFAULT_ESCL_PORT);
  char spool[1024], admin[64], hostname[256] = "";
  snprintf(spool, sizeof(spool), "%s/escl", spool_dir);
  snprintf(admin, sizeof(admin), "http://localhost:%d/", papplSystemGetHostPort(system));
  if (gethostname(hostname, sizeof(hostname)))
    hostname[0] = '\0';
  hostname[sizeof(hostname) - 1] = '\0';

  scan_service_t *scan = calloc(1, sizeof(*scan));
  if (!scan) {
    papplLog(system, PAPPL_LOGLEVEL_ERROR, "Unable to initialize eSCL.");
    return NULL;
  }
  // Acquire the directory lock before the core sweeps abandoned jobs.
  scan->spool_fd = make_dirs(spool) ? open(spool, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC) : -1;
  if (scan->spool_fd < 0 || flock(scan->spool_fd, LOCK_EX | LOCK_NB)) {
    papplLog(system, PAPPL_LOGLEVEL_ERROR, "Unable to use the eSCL spool at '%s': %s.",
             spool, strerror(errno));
    stop_scanner(scan);
    return NULL;
  }

  brj_escl_cfg_t config;
  brj_escl_cfg_default(&config);
  config.spool_dir = spool;
  config.scan_port = env_int("BRJ_DEVICE_SCAN_PORT", config.scan_port);
  config.get_host = scan_host;
  config.host_ctx = system;
  config.log = scan_log;
  config.log_ctx = system;
  config.unserved_timeout_ms = env_int("BRJ_ESCL_UNSERVED_TIMEOUT_MS", config.unserved_timeout_ms);
  config.finished_ttl_ms = env_int("BRJ_ESCL_FINISHED_TTL_MS", config.finished_ttl_ms);
  scan->core = brj_escl_new(&config);
  const char *uuid = papplSystemGetUUID(system);
  char *caps = brj_escl_caps_xml(config.model, uuid, admin);
  if (scan->core && caps)
    scan->http = brj_escl_http_start(scan->core, port, hostname, caps, scan_log, system);
  free(caps);

  if (!scan->http) {
    papplLog(system, PAPPL_LOGLEVEL_ERROR,
             "Unable to listen for eSCL on localhost:%d.", port);
    stop_scanner(scan);
    return NULL;
  }
  pappl_printer_t *printer = default_printer(system);
  char name[256], icon_path[256];
  if (printer && papplPrinterGetDNSSDName(printer, name, sizeof(name)) &&
      papplPrinterGetPath(printer, "icon-lg.png", icon_path, sizeof(icon_path))) {
    scan->dnssd = brj_escl_dnssd_start(name, port, uuid, papplSystemGetHostPort(system),
                                      icon_path, scan_log, system);
  }
  return scan;
}

static brj_buttons_t *start_buttons(pappl_system_t *system, brj_buttons_web_t **web) {
  if (!strcmp(env_or("BRJ_BUTTONS", "on"), "off"))
    return NULL;

  char state_dir[STATE_DIR_SIZE], path[1024], hostname[256] = "", error[256];
  pick_state_dir(state_dir, sizeof(state_dir));
  snprintf(path, sizeof(path), "%s/buttons.conf", state_dir);
  if (gethostname(hostname, sizeof(hostname)))
    hostname[0] = '\0';
  hostname[sizeof(hostname) - 1] = '\0';
  const char *home = env_or("HOME", "/tmp");
  const char *pam_service = env_or("BRJ_AUTH_SERVICE", "login");
  if (!strcmp(pam_service, "off"))
    pam_service = NULL;

  brj_buttons_cfg_t cfg;
  brj_buttons_cfg_default(&cfg);
  cfg.get_host = scan_host;
  cfg.host_ctx = system;
  cfg.log = scan_log;
  cfg.log_ctx = system;
  cfg.event_port = env_int("BRJ_BUTTON_PORT", cfg.event_port);
  cfg.snmp_port = env_int("BRJ_DEVICE_SNMP_PORT", cfg.snmp_port);
  cfg.scan_port = env_int("BRJ_DEVICE_SCAN_PORT", cfg.scan_port);
  cfg.register_interval_s = env_int("BRJ_BUTTON_REGISTER_S", cfg.register_interval_s);

  brj_buttons_conf_t conf;
  if (!brj_buttons_conf_load(cfg.model, path, home, hostname, &conf, error, sizeof(error)))
    papplLog(system, PAPPL_LOGLEVEL_WARN, "Unable to load scan-button settings: %s", error);
  brj_buttons_t *buttons = brj_buttons_start(&cfg, &conf);
  if (!buttons) {
    papplLog(system, PAPPL_LOGLEVEL_ERROR, "Unable to initialize scan buttons.");
    return NULL;
  }
  *web = brj_buttons_web_add(system, buttons, cfg.model, &conf, path, home,
                             cfg.event_port, pam_service);
  if (!*web)
    papplLog(system, PAPPL_LOGLEVEL_ERROR, "Unable to initialize /buttons settings.");
  return buttons;
}

pappl_system_t *brj_system_cb(int num_options, cups_option_t *options,
                              void *data) {
  (void)data;
  char state_dir[STATE_DIR_SIZE], spool_dir[900], jobs_dir[1024];
  pick_state_dir(state_dir, sizeof(state_dir));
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

  // Global PAPPL authentication would also require credentials for Print-Job.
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

static int read_server_options(const char *path, int count, cups_option_t **options) {
  FILE *fp = fopen(path, "r");
  if (!fp)
    return count;

  char line[8192];
  while (fgets(line, sizeof(line), fp)) {
    if (*line == '#' || *line == '\n')
      continue;
    cups_option_t *parsed = NULL;
    int n = cupsParseOptions(line, 0, &parsed);
    for (int i = 0; i < n; i++)
      if (!cupsGetOption(parsed[i].name, count, *options))
        count = cupsAddOption(parsed[i].name, parsed[i].value, count, options);
    cupsFreeOptions(n, parsed);
  }
  fclose(fp);
  return count;
}

static pappl_system_t *create_server(const char *base_name, int num_options,
                                    cups_option_t *options, void *data) {
  // Preserve PAPPL's command-line and configuration-file precedence.
  cups_option_t *settings = NULL;
  int count = 0;
  for (int i = 0; i < num_options; i++)
    count = cupsAddOption(options[i].name, options[i].value, count, &settings);

  char path[1024];
  const char *user_config = getenv("XDG_CONFIG_HOME");
  const char *user_home = getenv("HOME");
  if (user_config || user_home) {
    snprintf(path, sizeof(path), "%s%s/%s.conf", user_config ? user_config : user_home,
             user_config ? "" : "/.config", base_name);
    count = read_server_options(path, count, &settings);
  }
  const char *snap = getenv("SNAP_COMMON");
  snprintf(path, sizeof(path), "%s/%s.conf", snap ? snap : "/usr/local/etc", base_name);
  count = read_server_options(path, count, &settings);
  if (!snap) {
    snprintf(path, sizeof(path), "/etc/%s.conf", base_name);
    count = read_server_options(path, count, &settings);
  }

  pappl_system_t *system = brj_system_cb(count, settings, data);
  cupsFreeOptions(count, settings);
  return system;
}

int brj_server_cb(const char *base_name, int num_options, cups_option_t *options,
                  int num_files, char **files, void *data) {
  (void)files;
  if (num_files) {
    fprintf(stderr, "%s: The server command takes no files.\n", base_name);
    return 1;
  }
  pappl_system_t *system = create_server(base_name, num_options, options, data);
  if (!system)
    return 1;

  // Keep the Unix socket used by PAPPL's command-line clients.
  char socket_path[1024];
  uid_t uid = getuid();
  if (uid)
    snprintf(socket_path, sizeof(socket_path), "%s/%s%d.sock", papplGetTempDir(),
             base_name, (int)uid);
  else
    snprintf(socket_path, sizeof(socket_path), "%s/%s.sock", env_or("SNAP_COMMON", "/run"),
             base_name);
  papplSystemAddListeners(system, socket_path);

  char spool_dir[900];
  pick_dir(spool_dir, sizeof(spool_dir), "BRJ_SPOOL_DIR", "XDG_CACHE_HOME",
           ".cache", "/spool");
  scan_service_t *scan = start_scanner(system, spool_dir);
  brj_buttons_web_t *web = NULL;
  brj_buttons_t *buttons = start_buttons(system, &web);
  // PAPPL 1.4 returns from the run loop without emitting SYSTEM_STOPPED.
  papplSystemRun(system);
  brj_buttons_web_detach(web);
  brj_buttons_stop(buttons);
  stop_scanner(scan);
  // PAPPL 1.4 leaves detached HTTP threads running when the run loop
  // returns. They may still use the system and resource callback data.
  // Leave both alive until the dedicated server process exits.
  return 0;
}
