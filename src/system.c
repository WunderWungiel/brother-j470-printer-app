// SPDX-License-Identifier: GPL-3.0-or-later
// PAPPL system callback.
#define _POSIX_C_SOURCE 200809L
#include "system.h"

#include "buttons_web.h"
#include "driver.h"
#include "escl.h"
#include "escl_dnssd.h"
#include "escl_http.h"
#include "system_config.h"
#include "util.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define DEFAULT_IPP_PORT 631
#define DEFAULT_RAW_PORT 9100
#define DEFAULT_LISTEN_PORT 8631
#define DEFAULT_ESCL_PORT 8632

#define STATE_DIR_SIZE 900

static char state_file[1024];

// Older versions also offered 300 dpi. PAPPL refuses any change of a printer's
// defaults while one of them, here the saved resolution, isn't supported.
static void update_resolution(pappl_printer_t *printer, void *data) {
  (void)data;
  pappl_pr_driver_data_t d;
  if (!papplPrinterGetDriverData(printer, &d))
    return;
  for (int i = 0; i < d.num_resolution; i++)
    if (d.x_resolution[i] == d.x_default && d.y_resolution[i] == d.y_default)
      return;
  d.x_default = d.y_default = 600;
  if (!papplPrinterSetDriverDefaults(printer, &d, 0, NULL))
    papplLogPrinter(printer, PAPPL_LOGLEVEL_WARN,
                    "Can't change the saved default resolution to 600 dpi.");
}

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

// Whether another program holds the port on 127.0.0.1. PAPPL would then listen
// on ::1 alone, and clients that try IPv4 would reach the other program.
static bool port_taken(int port) {
  int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (fd < 0)
    return false;
  setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &(int){1}, sizeof(int));
  struct sockaddr_in addr = {.sin_family = AF_INET, .sin_port = htons((uint16_t)port),
                             .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
  bool taken = bind(fd, (struct sockaddr *)&addr, sizeof addr) != 0 && errno == EADDRINUSE;
  close(fd);
  return taken;
}

// $<override>, else $<xdg>/brother-j470<suffix>, else ~/<fallback>/brother-j470<suffix>.
static int pick_dir(char *buf, size_t len, const char *override,
                    const char *xdg, const char *fallback, const char *suffix) {
  const char *v = getenv(override);
  if (v && *v)
    return snprintf(buf, len, "%s", v);
  v = getenv(xdg);
  if (v && *v)
    return snprintf(buf, len, "%s/brother-j470%s", v, suffix);
  return snprintf(buf, len, "%s/%s/brother-j470%s", env_or("HOME", "/tmp"),
                  fallback, suffix);
}

static void pick_state_dir(char *buf, size_t len) {
  pick_dir(buf, len, "BRJ_STATE_DIR", "XDG_STATE_HOME", ".local/state", "");
}

static int lock_spool_dir(int parent, const char *name, const char *path, int flags) {
  int fd = openat(parent, name, O_RDONLY | O_DIRECTORY | O_CLOEXEC | flags);
  if (fd < 0) {
    fprintf(stderr, "brother-j470: cannot open spool directory '%s': %s\n",
            path, strerror(errno));
    return -1;
  }
  if (flock(fd, LOCK_EX | LOCK_NB) < 0) {
    if (errno == EWOULDBLOCK)
      fprintf(stderr, "brother-j470: spool directory '%s' is already owned by another service\n",
              path);
    else
      fprintf(stderr, "brother-j470: cannot lock spool directory '%s': %s\n",
              path, strerror(errno));
    close(fd);
    return -1;
  }
  return fd;
}

// Deletes spool files left by a killed service from the directory we locked.
static void sweep_spool(int fd) {
  int scan_fd = fcntl(fd, F_DUPFD_CLOEXEC, 0);
  if (scan_fd < 0)
    return;
  DIR *d = fdopendir(scan_fd);
  if (!d) {
    close(scan_fd);
    return;
  }
  struct dirent *e;
  while ((e = readdir(d))) {
    if (strncmp(e->d_name, "brj-job-", 8) == 0)
      unlinkat(fd, e->d_name, 0);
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

// PAPPL would announce every printer on loopback, and CUPS would list each
// one again as an automatic printer next to the user's own queue.
static void hide_printer(pappl_printer_t *printer, void *data) {
  (void)data;
  papplPrinterSetDNSSDName(printer, NULL);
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
  scan->spool_fd = brj_make_dirs(spool) ? open(spool, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC) : -1;
  if (scan->spool_fd < 0 || flock(scan->spool_fd, LOCK_EX | LOCK_NB)) {
    papplLog(system, PAPPL_LOGLEVEL_ERROR, "Unable to use the eSCL spool at '%s': %s.",
             spool, strerror(errno));
    stop_scanner(scan);
    return NULL;
  }

  brj_escl_cfg_t config;
  brj_escl_cfg_default(&config);
  config.spool_dir = spool;
  const char *profile_name = getenv("BRJ_SCAN_PROFILE");
  brj_scan_profile_t profile = BRJ_SCAN_PROFILE_COMPAT;
  if (profile_name && *profile_name && !brj_scan_profile_from_name(profile_name, &profile))
    papplLog(system, PAPPL_LOGLEVEL_ERROR,
             "Unknown BRJ_SCAN_PROFILE '%s'; using 'compat'.", profile_name);
  config.model = brj_model_j470dw_scan(profile);
  config.scan_port = env_int("BRJ_DEVICE_SCAN_PORT", config.scan_port);
  config.get_host = scan_host;
  config.host_ctx = system;
  config.log = scan_log;
  config.log_ctx = system;
  config.unserved_timeout_ms =
    brj_parse_duration_ms(getenv("BRJ_ESCL_UNSERVED_TIMEOUT_MS"), config.unserved_timeout_ms);
  config.finished_ttl_ms =
    brj_parse_duration_ms(getenv("BRJ_ESCL_FINISHED_TTL_MS"), config.finished_ttl_ms);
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
  char icon_path[256];
  if (printer && papplPrinterGetPath(printer, "icon-lg.png", icon_path, sizeof(icon_path))) {
    scan->dnssd = brj_escl_dnssd_start(papplPrinterGetName(printer), port, uuid, papplSystemGetHostPort(system),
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

pappl_system_t *brj_cli_system_cb(int num_options, cups_option_t *options,
                                  void *data) {
  (void)data;
  // PAPPL uses this object to list the driver table for the CLI.
  const char *logfile = cupsGetOption("log-file", num_options, options);
  return papplSystemCreate(PAPPL_SOPTIONS_NONE, "Brother MFC-J470DW", 0, NULL,
                           papplGetTempDir(), logfile ? logfile : "-",
                           parse_loglevel(cupsGetOption("log-level", num_options, options)),
                           NULL, false);
}

static pappl_system_t *create_service_system(int num_options, cups_option_t *options) {
  char state_dir[STATE_DIR_SIZE], spool_dir[900];
  pick_state_dir(state_dir, sizeof(state_dir));
  int len = pick_dir(spool_dir, sizeof(spool_dir), "BRJ_SPOOL_DIR",
                     "XDG_CACHE_HOME", ".cache", "/spool");
  if (len < 0 || (size_t)len >= sizeof(spool_dir)) {
    fprintf(stderr, "brother-j470: spool directory path is too long: '%s'\n",
            env_or("BRJ_SPOOL_DIR", spool_dir));
    return NULL;
  }
  if (!brj_make_dirs(spool_dir)) {
    fprintf(stderr, "brother-j470: cannot create spool directory '%s': %s\n",
            spool_dir, strerror(errno));
    return NULL;
  }
  int spool_fd = lock_spool_dir(AT_FDCWD, spool_dir, spool_dir, 0);
  if (spool_fd < 0)
    return NULL;

  enum { JOBS, PASSTHRU, HBP };
  struct {
    const char *name;
    int fd;
  } children[] = {
    [JOBS] = { "jobs", -1 },
    [PASSTHRU] = { "passthru", -1 },
    [HBP] = { "hbp", -1 },
  };
  size_t child_count = sizeof(children) / sizeof(children[0]);
  pappl_system_t *system = NULL;
  for (size_t i = 0; i < child_count; i++) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/%s", spool_dir, children[i].name);
    if (mkdirat(spool_fd, children[i].name, 0700) && errno != EEXIST) {
      fprintf(stderr, "brother-j470: cannot create spool directory '%s': %s\n",
              path, strerror(errno));
      goto fail;
    }
    children[i].fd = lock_spool_dir(spool_fd, children[i].name, path, O_NOFOLLOW);
    if (children[i].fd < 0)
      goto fail;
  }

  // PAPPL and libbrj take paths. Keep job access anchored to the locked
  // directories even when a configured path is renamed or repointed.
  char jobs_dir[32];
  snprintf(jobs_dir, sizeof(jobs_dir), "/proc/self/fd/%d", children[JOBS].fd);
  snprintf(brj_passthru_spool_dir, sizeof(brj_passthru_spool_dir),
           "/proc/self/fd/%d", children[PASSTHRU].fd);
  snprintf(brj_hbp_spool_dir, sizeof(brj_hbp_spool_dir),
           "/proc/self/fd/%d", children[HBP].fd);

  snprintf(brj_state_dir, sizeof(brj_state_dir), "%s", state_dir);
  brj_use_head_data = strcmp(env_or("BRJ_HEAD_DATA", "on"), "off") != 0;
  snprintf(state_file, sizeof(state_file), "%s/state.conf", state_dir);
  if (!brj_make_dirs(state_dir)) {
    fprintf(stderr, "brother-j470: cannot create state directory '%s': %s\n",
            state_dir, strerror(errno));
    goto fail;
  }

  const char *logfile = cupsGetOption("log-file", num_options, options);
  pappl_loglevel_t loglevel =
    parse_loglevel(cupsGetOption("log-level", num_options, options));
  int port = env_int("BRJ_LISTEN_PORT", DEFAULT_LISTEN_PORT);
  // No default: every printer has its own name (BRW<MAC>.local).
  brj_device_host = env_or("BRJ_DEVICE_HOST", NULL);
  int device_port = env_int("BRJ_DEVICE_IPP_PORT", DEFAULT_IPP_PORT);
  brj_raw_port = env_int("BRJ_DEVICE_RAW_PORT", DEFAULT_RAW_PORT);
  brj_raw_close_timeout_ms =
    brj_parse_duration_ms(getenv("BRJ_DEVICE_RAW_CLOSE_TIMEOUT_MS"), 0);

  // Global PAPPL authentication would also require credentials for Print-Job.
  system = papplSystemCreate(
    PAPPL_SOPTIONS_MULTI_QUEUE | PAPPL_SOPTIONS_WEB_INTERFACE,
    "Brother MFC-J470DW", port, "_print,_universal", jobs_dir,
    logfile ? logfile : "-", loglevel, NULL, false);
  if (!system)
    goto fail;
  if (port_taken(port) || !papplSystemAddListeners(system, "localhost")) {
    papplLog(system, PAPPL_LOGLEVEL_FATAL,
             "Unable to listen on localhost:%d.", port);
    goto fail;
  }
  // PAPPL manages its own jobs directory. Sweep only libbrj's spools.
  sweep_spool(children[PASSTHRU].fd);
  sweep_spool(children[HBP].fd);

  brj_device_register_scheme();
  papplSystemSetPrinterDrivers(system, 1, brj_drivers, brj_autoadd_cb, hide_printer,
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
      goto fail;
    }
    char uri[1024];
    brj_device_uri(uri, sizeof(uri), brj_device_host, device_port);
    pappl_printer_t *printer =
      papplPrinterCreate(system, 0, "MFC-J470DW", BRJ_DRIVER_NAME,
                         brj_drivers[0].device_id, uri);
    if (!printer) {
      papplLog(system, PAPPL_LOGLEVEL_FATAL, "Unable to create printer: %s",
               strerror(errno));
      goto fail;
    }
    papplSystemSetDefaultPrinterID(system, papplPrinterGetID(printer));
    created = true;
  }
  // Saved state from older versions sets the names again after creation.
  papplSystemIteratePrinters(system, hide_printer, NULL);
  papplSystemIteratePrinters(system, update_resolution, NULL);
  papplSystemSetSaveCallback(system, save_state, state_file);
  // PAPPL only saves on changes made while running, so a printer created
  // here would otherwise keep following BRJ_DEVICE_* until the first edit.
  if (created && !papplSystemSaveState(system, state_file))
    papplLog(system, PAPPL_LOGLEVEL_WARN, "Unable to save state to '%s'.",
             state_file);
  papplSystemAddTimerCallback(system, time(NULL), BRJ_STATUS_TICK,
                              brj_status_timer_cb, NULL);
  // The process owns the lock fds after startup. PAPPL's detached HTTP
  // threads can still use the spool after papplSystemRun returns.
  return system;

fail:
  if (system)
    papplSystemDelete(system);
  for (size_t i = 0; i < child_count; i++)
    if (children[i].fd >= 0)
      close(children[i].fd);
  close(spool_fd);
  return NULL;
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
                                    cups_option_t *options) {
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

  pappl_system_t *system = create_service_system(count, settings);
  cupsFreeOptions(count, settings);
  return system;
}

int brj_server_cb(const char *base_name, int num_options, cups_option_t *options,
                  int num_files, char **files, void *data) {
  (void)files;
  (void)data;
  if (num_files) {
    fprintf(stderr, "%s: The server command takes no files.\n", base_name);
    return 1;
  }
  pappl_system_t *system = create_server(base_name, num_options, options);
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
