// PAPPL driver for the MFC-J470DW (Phase 1: PWG pass-through).
#include "driver.h"

#include <brj.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

pappl_pr_driver_t brj_drivers[1] = {
  { BRJ_DRIVER_NAME, "Brother MFC-J470DW", "MFG:Brother;MDL:MFC-J470DW;", NULL },
};

char brj_passthru_spool_dir[1024];

// ---- device scheme -------------------------------------------------------

static bool dev_open(pappl_device_t *device, const char *device_uri,
                     const char *name) {
  (void)device; (void)device_uri; (void)name;
  return true;
}

static void dev_close(pappl_device_t *device) { (void)device; }

static ssize_t dev_read(pappl_device_t *device, void *buffer, size_t bytes) {
  (void)device; (void)buffer; (void)bytes;
  return 0;
}

static ssize_t dev_write(pappl_device_t *device, const void *buffer,
                         size_t bytes) {
  (void)device; (void)buffer;
  return (ssize_t)bytes;  // nothing is ever sent over the device
}

static bool dev_list(pappl_device_cb_t cb, void *data,
                     pappl_deverror_cb_t err_cb, void *err_data) {
  (void)err_cb; (void)err_data;
  char uri[1024];
  brj_device_uri(uri, sizeof(uri), "BRW2C337A54A224.local", 631);
  cb("Brother MFC-J470DW (IPP pass-through)", uri,
     "MFG:Brother;MDL:MFC-J470DW;", data);
  return false;  // false = keep listing other schemes
}

void brj_device_register_scheme(void) {
  papplDeviceAddScheme(BRJ_DEVICE_SCHEME, PAPPL_DEVTYPE_CUSTOM_NETWORK,
                       dev_list, dev_open, dev_close, dev_read, dev_write,
                       NULL, NULL);
}

void brj_device_uri(char *buf, size_t bufsize, const char *host, int port) {
  httpAssembleURI(HTTP_URI_CODING_ALL, buf, (int)bufsize, BRJ_DEVICE_SCHEME,
                  NULL, host, port, "/ipp/print");
}

// Splits a brj-ipp device URI into host, port and resource.
static bool split_device_uri(const char *uri, char *host, size_t hostlen,
                             int *port, char *resource, size_t reslen) {
  char scheme[32], userpass[256];
  if (!uri ||
      httpSeparateURI(HTTP_URI_CODING_ALL, uri, scheme, sizeof(scheme),
                      userpass, sizeof(userpass), host, (int)hostlen, port,
                      resource, (int)reslen) < HTTP_URI_STATUS_OK ||
      strcmp(scheme, BRJ_DEVICE_SCHEME) != 0)
    return false;
  if (*port <= 0)
    *port = 631;
  return true;
}

// ---- autoadd / driver data -----------------------------------------------

const char *brj_autoadd_cb(const char *device_info, const char *device_uri,
                           const char *device_id, void *data) {
  (void)device_info; (void)device_uri; (void)data;
  return device_id && strstr(device_id, "MDL:MFC-J470DW") ? BRJ_DRIVER_NAME
                                                          : NULL;
}

static bool rstartjob(pappl_job_t *job, pappl_pr_options_t *options,
                      pappl_device_t *device);
static bool rstartpage(pappl_job_t *job, pappl_pr_options_t *options,
                       pappl_device_t *device, unsigned page);
static bool rwriteline(pappl_job_t *job, pappl_pr_options_t *options,
                       pappl_device_t *device, unsigned y,
                       const unsigned char *line);
static bool rendpage(pappl_job_t *job, pappl_pr_options_t *options,
                     pappl_device_t *device, unsigned page);
static bool rendjob(pappl_job_t *job, pappl_pr_options_t *options,
                    pappl_device_t *device);
static bool status_cb(pappl_printer_t *printer);

bool brj_driver_cb(pappl_system_t *system, const char *driver_name,
                   const char *device_uri, const char *device_id,
                   pappl_pr_driver_data_t *d, ipp_t **driver_attrs,
                   void *data) {
  (void)device_uri; (void)device_id; (void)driver_attrs; (void)data;
  if (strcmp(driver_name, BRJ_DRIVER_NAME) != 0) {
    papplLog(system, PAPPL_LOGLEVEL_ERROR, "Unknown driver '%s'.", driver_name);
    return false;
  }
  const brj_model_t *m = brj_model_j470dw();

  d->rstartjob_cb = rstartjob;
  d->rstartpage_cb = rstartpage;
  d->rwriteline_cb = rwriteline;
  d->rendpage_cb = rendpage;
  d->rendjob_cb = rendjob;
  d->status_cb = status_cb;

  snprintf(d->make_and_model, sizeof(d->make_and_model), "%s", m->make_and_model);
  d->ppm = 33;        // device's pages-per-minute
  d->ppm_color = 27;  // device's pages-per-minute-color
  d->kind = PAPPL_KIND_DOCUMENT | PAPPL_KIND_PHOTO;
  d->has_supplies = true;

  d->raster_types = PAPPL_PWG_RASTER_TYPE_SRGB_8 | PAPPL_PWG_RASTER_TYPE_SGRAY_8;
  d->color_supported = PAPPL_COLOR_MODE_AUTO | PAPPL_COLOR_MODE_COLOR |
                       PAPPL_COLOR_MODE_MONOCHROME;
  // Matches the device. CUPS turns "auto" into a *Gray default queue.
  d->color_default = PAPPL_COLOR_MODE_COLOR;
  d->sides_supported = PAPPL_SIDES_ONE_SIDED | PAPPL_SIDES_TWO_SIDED_LONG_EDGE |
                       PAPPL_SIDES_TWO_SIDED_SHORT_EDGE;
  d->sides_default = PAPPL_SIDES_ONE_SIDED;
  d->duplex = PAPPL_DUPLEX_NORMAL;  // libbrj rotates back sides itself
  d->quality_default = IPP_QUALITY_NORMAL;

  d->num_resolution = 1;
  d->x_resolution[0] = d->y_resolution[0] = 300;
  d->x_default = d->y_default = 300;

  d->left_right = m->margin_left;
  d->bottom_top = m->margin_top;
  // PAPPL can only offer borderless for every size or none, and the device
  // supports it for 8 of the 13. Phase 1 offers none; per-size margins
  // (brj_media_size_t.borderless, envelope margins) come with Phase 2.
  d->borderless = false;
  d->num_media = 0;
  for (size_t i = 0; i < m->num_sizes && d->num_media < PAPPL_MAX_MEDIA; i++)
    d->media[d->num_media++] = m->sizes[i].pwg_name;
  d->num_type = 0;
  for (size_t i = 0; i < m->num_media_types && d->num_type < PAPPL_MAX_TYPE; i++)
    d->type[d->num_type++] = m->media_types[i].pwg;

  d->num_source = 1;
  d->source[0] = "main";

  const brj_media_size_t *a4 = brj_model_find_size(m, "iso_a4_210x297mm");
  pappl_media_col_t *mc = &d->media_ready[0];
  memset(mc, 0, sizeof(*mc));
  snprintf(mc->size_name, sizeof(mc->size_name), "%s", a4->pwg_name);
  mc->size_width = a4->width;
  mc->size_length = a4->length;
  mc->left_margin = m->margin_left;
  mc->right_margin = m->margin_right;
  mc->top_margin = m->margin_top;
  mc->bottom_margin = m->margin_bottom;
  snprintf(mc->source, sizeof(mc->source), "main");
  snprintf(mc->type, sizeof(mc->type), "stationery");
  d->media_default = *mc;
  return true;
}

// ---- raster callbacks -----------------------------------------------------

static const char *sides_keyword(pappl_sides_t sides) {
  switch (sides) {
  case PAPPL_SIDES_TWO_SIDED_LONG_EDGE: return "two-sided-long-edge";
  case PAPPL_SIDES_TWO_SIDED_SHORT_EDGE: return "two-sided-short-edge";
  default: return "one-sided";
  }
}

static bool rstartjob(pappl_job_t *job, pappl_pr_options_t *o,
                      pappl_device_t *device) {
  (void)device;
  pappl_printer_t *printer = papplJobGetPrinter(job);
  char host[256], resource[256];
  int port;
  if (!split_device_uri(papplPrinterGetDeviceURI(printer), host, sizeof(host),
                        &port, resource, sizeof(resource))) {
    papplLogJob(job, PAPPL_LOGLEVEL_ERROR, "Bad device URI '%s'.",
                papplPrinterGetDeviceURI(printer));
    return false;
  }
  brj_passthru_cfg_t cfg = {
    .host = host, .port = port, .resource = resource,
    .spool_dir = brj_passthru_spool_dir,
    .max_attempts = 3, .retry_delay_ms = 10000,
  };
  brj_passthru_job_t pj = {
    .job_name = papplJobGetName(job),
    .user = papplJobGetUsername(job),
    .media = o->media.size_name[0] ? o->media.size_name : NULL,
    .media_type = o->media.type[0] ? o->media.type : NULL,
    .sides = sides_keyword(o->sides),
    .color_mode = o->header.cupsColorSpace == CUPS_CSPACE_SW ? "monochrome"
                                                             : "color",
    // The device supports only normal and high; PAPPL also offers draft.
    .quality = o->print_quality == IPP_QUALITY_HIGH ? IPP_QUALITY_HIGH
                                                     : IPP_QUALITY_NORMAL,
    // PAPPL renders each copy as pages for formats it rasterizes itself
    // (JPEG, PNG), but streams PWG raster input once: there the device
    // must make the copies.
    .copies = strcmp(papplJobGetFormat(job), "image/pwg-raster") == 0
                ? o->copies : 1,
  };
  brj_passthru_t *p = brj_passthru_begin(&cfg, &pj);
  if (!p) {
    papplLogJob(job, PAPPL_LOGLEVEL_ERROR,
                "Unable to create pass-through spool in '%s'.", cfg.spool_dir);
    return false;
  }
  papplJobSetData(job, p);
  papplLogJob(job, PAPPL_LOGLEVEL_INFO, "Passing through to ipp://%s:%d%s.",
              host, port, resource);
  return true;
}

static bool rstartpage(pappl_job_t *job, pappl_pr_options_t *o,
                       pappl_device_t *device, unsigned page) {
  (void)device;
  brj_passthru_t *p = papplJobGetData(job);
  // PAPPL counts pages from 0; libbrj from 1 (and tracks sides itself).
  return p && brj_passthru_start_page(p, &o->header, page + 1);
}

static bool rwriteline(pappl_job_t *job, pappl_pr_options_t *o,
                       pappl_device_t *device, unsigned y,
                       const unsigned char *line) {
  (void)o; (void)device;
  brj_passthru_t *p = papplJobGetData(job);
  return p && brj_passthru_write_line(p, y, line);
}

static bool rendpage(pappl_job_t *job, pappl_pr_options_t *o,
                     pappl_device_t *device, unsigned page) {
  (void)o; (void)device; (void)page;
  brj_passthru_t *p = papplJobGetData(job);
  return p && brj_passthru_end_page(p);
}

static bool rendjob(pappl_job_t *job, pappl_pr_options_t *o,
                    pappl_device_t *device) {
  (void)o; (void)device;
  brj_passthru_t *p = papplJobGetData(job);
  papplJobSetData(job, NULL);
  if (!p)
    return false;
  if (papplJobIsCanceled(job)) {
    brj_passthru_abort(p);
    return true;
  }
  char err[512] = "";
  if (!brj_passthru_finish(p, err, sizeof(err))) {
    papplLogJob(job, PAPPL_LOGLEVEL_ERROR, "%s", err);
    return false;
  }
  return true;
}

// ---- status ---------------------------------------------------------------

static bool has_prefix_token(const char *reasons, const char *prefix) {
  size_t n = strlen(prefix);
  for (const char *s = reasons; s && *s;) {
    if (strncmp(s, prefix, n) == 0)
      return true;
    s = strchr(s, ',');
    if (s)
      s++;
  }
  return false;
}

pappl_preason_t brj_reasons_to_pappl(const char *reasons) {
  pappl_preason_t r = PAPPL_PREASON_NONE;
  if (has_prefix_token(reasons, "media-empty")) r |= PAPPL_PREASON_MEDIA_EMPTY;
  if (has_prefix_token(reasons, "media-jam")) r |= PAPPL_PREASON_MEDIA_JAM;
  if (has_prefix_token(reasons, "cover-open") ||
      has_prefix_token(reasons, "door-open"))
    r |= PAPPL_PREASON_COVER_OPEN;
  if (has_prefix_token(reasons, "marker-supply-low"))
    r |= PAPPL_PREASON_MARKER_SUPPLY_LOW;
  if (has_prefix_token(reasons, "marker-supply-empty"))
    r |= PAPPL_PREASON_MARKER_SUPPLY_EMPTY;
  return r;
}

// Reasons this driver owns; everything else PAPPL manages itself.
static const pappl_preason_t owned_reasons =
  PAPPL_PREASON_OTHER | PAPPL_PREASON_MEDIA_EMPTY | PAPPL_PREASON_MEDIA_JAM |
  PAPPL_PREASON_COVER_OPEN | PAPPL_PREASON_MARKER_SUPPLY_LOW |
  PAPPL_PREASON_MARKER_SUPPLY_EMPTY;

static void marker_to_supply(const brj_marker_t *mk, pappl_supply_t *s) {
  static const struct { const char *name; pappl_supply_color_t color;
                        const char *desc; } map[] = {
    { "BK", PAPPL_SUPPLY_COLOR_BLACK, "Black Ink" },
    { "C", PAPPL_SUPPLY_COLOR_CYAN, "Cyan Ink" },
    { "M", PAPPL_SUPPLY_COLOR_MAGENTA, "Magenta Ink" },
    { "Y", PAPPL_SUPPLY_COLOR_YELLOW, "Yellow Ink" },
  };
  memset(s, 0, sizeof(*s));
  s->color = PAPPL_SUPPLY_COLOR_NO_COLOR;
  snprintf(s->description, sizeof(s->description), "%s", mk->name);
  for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
    if (strcmp(mk->name, map[i].name) == 0) {
      s->color = map[i].color;
      snprintf(s->description, sizeof(s->description), "%s", map[i].desc);
    }
  }
  s->is_consumed = true;
  s->level = mk->level == BRJ_LEVEL_UNKNOWN ? -1 : mk->level;
  s->type = PAPPL_SUPPLY_TYPE_INK;
}

// Status refresh. One worker thread does the network queries and keeps the
// results in the cache below; it never touches PAPPL objects, so it can
// neither hold a PAPPL lock while waiting on the network nor use the
// system after shutdown. brj_status_timer_cb (PAPPL's main loop) applies
// cached results to the printers and asks for new queries.

#define MAX_SLOTS 8
#define QUERY_TIMEOUT_MS 5000
#define MIN_QUERY_GAP 5  // seconds between queries of one printer

typedef struct {
  int printer_id;          // 0 = unused
  char uri[1024];
  bool want;               // query requested, not yet taken by the worker
  time_t last_query;       // when the worker last took the request
  unsigned gen, applied;   // result generation; last one applied
  bool reachable;
  brj_status_t st;
  int logged;              // -1 nothing logged yet, 0 unreachable, 1 reachable
} status_slot_t;

static pthread_mutex_t slots_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t slots_cond = PTHREAD_COND_INITIALIZER;
static status_slot_t slots[MAX_SLOTS];
static pthread_once_t worker_once = PTHREAD_ONCE_INIT;
static bool worker_ok;

static void *status_worker(void *arg) {
  (void)arg;
  for (;;) {
    struct { int id; char uri[1024]; } todo[MAX_SLOTS];
    size_t n = 0;
    pthread_mutex_lock(&slots_lock);
    for (;;) {
      for (size_t i = 0; i < MAX_SLOTS; i++)
        if (slots[i].printer_id && slots[i].want) {
          slots[i].want = false;
          slots[i].last_query = time(NULL);
          todo[n].id = slots[i].printer_id;
          snprintf(todo[n].uri, sizeof(todo[n].uri), "%s", slots[i].uri);
          n++;
        }
      if (n)
        break;
      pthread_cond_wait(&slots_cond, &slots_lock);
    }
    pthread_mutex_unlock(&slots_lock);

    for (size_t k = 0; k < n; k++) {
      char host[256], resource[256];
      int port;
      brj_status_t st;
      bool ok = split_device_uri(todo[k].uri, host, sizeof(host), &port,
                                 resource, sizeof(resource)) &&
                brj_status_query(host, port, resource, QUERY_TIMEOUT_MS, &st);
      pthread_mutex_lock(&slots_lock);
      for (size_t i = 0; i < MAX_SLOTS; i++)
        if (slots[i].printer_id == todo[k].id &&
            strcmp(slots[i].uri, todo[k].uri) == 0) {
          slots[i].reachable = ok;
          if (ok)
            slots[i].st = st;
          slots[i].gen++;
        }
      pthread_mutex_unlock(&slots_lock);
    }
  }
  return NULL;
}

static void start_worker(void) {
  pthread_t t;
  pthread_attr_t attr;
  pthread_attr_init(&attr);
  pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
  worker_ok = pthread_create(&t, &attr, status_worker, NULL) == 0;
  pthread_attr_destroy(&attr);
}

// Slot for printer id with device uri; (re)claimed if needed. Lock held.
static status_slot_t *find_slot(int id, const char *uri) {
  status_slot_t *free_slot = NULL;
  for (size_t i = 0; i < MAX_SLOTS; i++) {
    if (slots[i].printer_id == id) {
      if (strcmp(slots[i].uri, uri) != 0) {  // device URI changed
        memset(&slots[i], 0, sizeof(slots[i]));
        slots[i].printer_id = id;
        snprintf(slots[i].uri, sizeof(slots[i].uri), "%s", uri);
        slots[i].logged = -1;
      }
      return &slots[i];
    }
    if (!slots[i].printer_id && !free_slot)
      free_slot = &slots[i];
  }
  if (free_slot) {
    memset(free_slot, 0, sizeof(*free_slot));
    free_slot->printer_id = id;
    snprintf(free_slot->uri, sizeof(free_slot->uri), "%s", uri);
    free_slot->logged = -1;
  }
  return free_slot;
}

// Asks the worker to query this printer's device, unless it did so lately.
static void request_query(pappl_printer_t *printer, bool force) {
  const char *uri = papplPrinterGetDeviceURI(printer);
  if (!uri)
    return;
  pthread_once(&worker_once, start_worker);
  if (!worker_ok)
    return;
  pthread_mutex_lock(&slots_lock);
  status_slot_t *s = find_slot(papplPrinterGetID(printer), uri);
  if (s && (force || time(NULL) - s->last_query >= MIN_QUERY_GAP)) {
    s->want = true;
    pthread_cond_signal(&slots_cond);
  }
  pthread_mutex_unlock(&slots_lock);
}

// Applies this printer's latest query result, if it has not been yet.
static void apply_status(pappl_printer_t *printer) {
  const char *uri = papplPrinterGetDeviceURI(printer);
  if (!uri)
    return;
  pthread_mutex_lock(&slots_lock);
  status_slot_t *s = find_slot(papplPrinterGetID(printer), uri);
  if (!s || s->gen == s->applied) {
    pthread_mutex_unlock(&slots_lock);
    return;
  }
  s->applied = s->gen;
  bool reachable = s->reachable, changed = s->logged != (int)reachable;
  s->logged = reachable;
  brj_status_t st = s->st;
  pthread_mutex_unlock(&slots_lock);

  if (!reachable) {
    if (changed)
      papplLogPrinter(printer, PAPPL_LOGLEVEL_WARN,
                      "Device unreachable at %s.", uri);
    papplPrinterSetReasons(printer, PAPPL_PREASON_OTHER,
                           owned_reasons & ~PAPPL_PREASON_OTHER);
    return;
  }
  if (changed)
    papplLogPrinter(printer, PAPPL_LOGLEVEL_INFO, "Device reachable at %s.", uri);
  pappl_supply_t supplies[BRJ_MAX_MARKERS];
  for (size_t i = 0; i < st.num_markers; i++)
    marker_to_supply(&st.markers[i], &supplies[i]);
  papplPrinterSetSupplies(printer, (int)st.num_markers, supplies);
  pappl_preason_t add = brj_reasons_to_pappl(st.reasons);
  papplPrinterSetReasons(printer, add, owned_reasons & ~add);
}

static void timer_printer(pappl_printer_t *printer, void *data) {
  apply_status(printer);
  if (*(bool *)data)
    request_query(printer, true);
}

bool brj_status_timer_cb(pappl_system_t *system, void *data) {
  (void)data;
  static time_t last_request;
  time_t now = time(NULL);
  bool query = now - last_request >= BRJ_STATUS_INTERVAL;
  if (query)
    last_request = now;
  papplSystemIteratePrinters(system, timer_printer, &query);
  return true;
}

static bool status_cb(pappl_printer_t *printer) {
  // Never block a client request on the network: ask for a fresh query;
  // this request sees the last applied values.
  request_query(printer, false);
  return true;
}
