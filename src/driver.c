// SPDX-License-Identifier: GPL-3.0-or-later
// PAPPL driver for the MFC-J470DW: native HBP printing to the raw port,
// or PWG pass-through to the device's IPP endpoint.
#include "driver.h"

#include "devlock.h"
#include "rendering.h"

#include <brj.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

pappl_pr_driver_t brj_drivers[1] = {
  { BRJ_DRIVER_NAME, "Brother MFC-J470DW", "MFG:Brother;MDL:MFC-J470DW;", NULL },
};

char brj_passthru_spool_dir[1024];
char brj_hbp_spool_dir[1024];
char brj_state_dir[900];
bool brj_use_head_data = true;
int brj_raw_port = 9100;
int brj_raw_close_timeout_ms = 0;
const char *brj_device_host = NULL;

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
  if (!brj_device_host)
    return false;  // nothing configured to list
  char uri[1024];
  brj_device_uri(uri, sizeof(uri), brj_device_host, 631);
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
bool brj_device_split_uri(const char *uri, char *host, size_t hostlen,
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
static void request_query(pappl_printer_t *printer, bool force);

bool brj_driver_cb(pappl_system_t *system, const char *driver_name,
                   const char *device_uri, const char *device_id,
                   pappl_pr_driver_data_t *d, ipp_t **driver_attrs,
                   void *data) {
  (void)device_uri; (void)device_id; (void)data;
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
  d->quality_default = IPP_QUALITY_NORMAL;  // PAPPL offers draft, normal, high

  d->num_resolution = 0;
  for (size_t i = 0; i < m->num_resolutions && i < PAPPL_MAX_RESOLUTION; i++) {
    d->x_resolution[i] = d->y_resolution[i] = m->resolutions[i];
    d->num_resolution++;
  }
  d->x_default = d->y_default = 600;

  d->left_right = m->margin_left;
  d->bottom_top = m->margin_top;
  // PAPPL can only offer borderless for every size or none. The device
  // supports it for some sizes and media; brj_hbp_resolve prints the others
  // bordered and says so in the job log.
  d->borderless = true;
  d->num_media = 0;
  for (size_t i = 0; i < m->num_sizes && d->num_media < PAPPL_MAX_MEDIA; i++)
    d->media[d->num_media++] = m->sizes[i].pwg_name;
  if (d->num_media + 2 <= PAPPL_MAX_MEDIA) { // BRJ_CUSTOM_*
    d->media[d->num_media++] = "custom_min_88.9x127mm";
    d->media[d->num_media++] = "custom_max_215.9x355.6mm";
  }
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

  // Vendor options, listed with their choices under "Printing Defaults".
  static const struct { const char *name, *dflt, *values[5]; } vendor[] = {
    { "brother-quality", "standard", { "standard", "photographic" } },
    { "brother-ink-save", "off", { "off", "on" } },
    // auto: as Brother's dialog sets it for the paper and quality.
    { "brother-bidirectional", "auto", { "auto", "on", "off" } },
    // auto: vivid on plain paper, natural on every other.
    { "brother-color-mode", "auto", { "auto", "natural", "vivid", "none" } },
    // Plain paper: less ink for paper that dries slowly, or on two sides.
    { "brother-slow-drying", "off", { "off", "on" } },
    { "brother-two-sided-mode", "normal", { "normal", "1", "2" } },
    { "brother-halftone", "diffusion", { "diffusion", "dither" } },
    // speed: photo pages as JPEG, where Brother's driver can do it.
    { "brother-transfer", "quality", { "quality", "speed" } },
    // Native: on uses the numbers below (brj_enhance_values).
    { "brother-color-enhancement", "off", { "off", "on" } },
    // Native plain paper: like Brother's Windows driver, or like the printer.
    { "brother-color-match", "windows", { "windows", "printer" } },
    { "brother-rendering", "native", { "native", "printer", "auto" } },
  };
  if (!*driver_attrs)
    *driver_attrs = ippNew();
  d->num_vendor = 0;
  for (size_t i = 0; i < sizeof(vendor) / sizeof(vendor[0]); i++) {
    char name[128];
    d->vendor[d->num_vendor++] = vendor[i].name;
    snprintf(name, sizeof(name), "%s-supported", vendor[i].name);
    int num_values = 0;
    while (vendor[i].values[num_values])
      num_values++;
    ippAddStrings(*driver_attrs, IPP_TAG_PRINTER, IPP_TAG_KEYWORD, name,
                  num_values, NULL, vendor[i].values);
    snprintf(name, sizeof(name), "%s-default", vendor[i].name);
    ippAddString(*driver_attrs, IPP_TAG_PRINTER, IPP_TAG_KEYWORD, name, NULL,
                 vendor[i].dflt);
  }
  static char numbers[BRJ_ENHANCE_VALUES][32];
  for (int i = 0; i < BRJ_ENHANCE_VALUES; i++) {
    const int most = brj_enhance_values[i].most;
    char name[128];
    snprintf(numbers[i], sizeof(numbers[i]), "brother-%s", brj_enhance_values[i].name);
    d->vendor[d->num_vendor++] = numbers[i];
    snprintf(name, sizeof(name), "%s-supported", numbers[i]);
    ippAddRange(*driver_attrs, IPP_TAG_PRINTER, name, -most, most);
    snprintf(name, sizeof(name), "%s-default", numbers[i]);
    ippAddInteger(*driver_attrs, IPP_TAG_PRINTER, IPP_TAG_INTEGER, name, 0);
  }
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

// One job's backend, kept with papplJobSetData.
typedef struct {
  brj_hbp_job_t *hbp;   // native, or
  brj_passthru_t *pt;   // pass-through
  // Pass-through of a 600 dpi raster: the device takes 300 dpi only, so
  // each pair of lines is averaged down (brj_halve_*).
  bool halve;
  cups_page_header2_t half;
  unsigned char *prev, *out;  // full-res even line; half-res output line
  unsigned full_width, bpp;   // full-res pixels, bytes per pixel
  bool have_prev;
  unsigned prev_y;
  unsigned char *turned;       // wide raster buffered in paper feed order
  unsigned lines;             // lines written to the current page
  // Pictures: pages after the first repeat it. The HBP job or the device
  // makes the copies.
  bool first_page_only, skip_page;
  unsigned pages_started;
  // Set when a driver callback failed. PAPPL ignores rwriteline's result,
  // and its image filters call rendjob before marking the job aborted.
  bool failed;
  // Where the effective job differs from the request: one sentence each,
  // published as job-state-message when the job is handed off.
  char notes[640];
  bool notes_cut;             // a note did not fit (it is in the job log)
} brj_job_t;

// Logs a warning and keeps it for the job message. Returns false if the job
// already has this note (a per-page fact is reported once).
static bool job_note(pappl_job_t *job, brj_job_t *bj, const char *fmt, ...)
  _PAPPL_FORMAT(3, 4);
static bool job_note(pappl_job_t *job, brj_job_t *bj, const char *fmt, ...) {
  char text[sizeof(bj->notes)];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(text, sizeof(text), fmt, ap);
  va_end(ap);
  if (strstr(bj->notes, text))
    return false;
  papplLogJob(job, PAPPL_LOGLEVEL_WARN, "%s", text);
  size_t len = strlen(bj->notes);
  if (len + (len ? 1 : 0) + strlen(text) >= sizeof(bj->notes))
    bj->notes_cut = true;
  else
    snprintf(bj->notes + len, sizeof(bj->notes) - len, "%s%s", len ? " " : "",
             text);
  return true;
}

// A callback failure that leaves nothing to send: log it and make it the
// job's message, which rendjob then keeps.
static bool job_fail(pappl_job_t *job, brj_job_t *bj, const char *fmt, ...)
  _PAPPL_FORMAT(3, 4);
static bool job_fail(pappl_job_t *job, brj_job_t *bj, const char *fmt, ...) {
  char text[512];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(text, sizeof(text), fmt, ap);
  va_end(ap);
  if (!bj->failed) {
    bj->failed = true;
    papplLogJob(job, PAPPL_LOGLEVEL_ERROR, "%s", text);
    papplJobSetMessage(job, "%s", text);
  }
  return false;
}

static void job_free(brj_job_t *bj) {
  if (!bj)
    return;
  free(bj->prev);
  free(bj->out);
  free(bj->turned);
  free(bj);
}

static bool job_canceled(void *ctx) {
  return papplJobIsCanceled((pappl_job_t *)ctx);
}

// Formats PAPPL can hand libbrj's HBP pipeline (as brj_hbp_start_page).
static bool native_raster_ok(const cups_page_header2_t *h) {
  cups_cspace_t cs = h->cupsColorSpace;
  bool rgb = cs == CUPS_CSPACE_SRGB || cs == CUPS_CSPACE_RGB ||
             cs == CUPS_CSPACE_ADOBERGB;
  bool gray = cs == CUPS_CSPACE_SW || cs == CUPS_CSPACE_W;
  unsigned dpi = h->HWResolution[0];
  return h->cupsBitsPerColor == 8 &&
         ((rgb && h->cupsBitsPerPixel == 24) ||
          (gray && h->cupsBitsPerPixel == 8)) &&
         dpi == h->HWResolution[1] && (dpi == 300 || dpi == 600);
}

static bool margins_zero(const pappl_media_col_t *mc) {
  return mc->left_margin == 0 && mc->right_margin == 0 &&
         mc->top_margin == 0 && mc->bottom_margin == 0;
}

// A vendor option: the job's own value, else the printer's "<name>-default"
// (PAPPL fills o->vendor from job attributes only).
static bool vendor_is(const pappl_pr_options_t *o, ipp_t *printer_attrs,
                      const char *name, const char *value) {
  const char *v = cupsGetOption(name, o->num_vendor, o->vendor);
  if (!v) {
    char defname[128];
    snprintf(defname, sizeof(defname), "%s-default", name);
    v = ippGetString(ippFindAttribute(printer_attrs, defname, IPP_TAG_KEYWORD),
                     0, NULL);
  }
  return v && strcmp(v, value) == 0;
}

// The colour enhancement's numbers, from the same places; 0 for one out of
// range.
static brj_enhance_t vendor_enhancement(const pappl_pr_options_t *o, ipp_t *printer_attrs) {
  brj_enhance_t e = {0};
  for (int i = 0; i < BRJ_ENHANCE_VALUES; i++) {
    char name[64], value[32];
    snprintf(name, sizeof(name), "brother-%s", brj_enhance_values[i].name);
    const char *v = cupsGetOption(name, o->num_vendor, o->vendor);
    if (!v) {
      strcat(name, "-default");
      ipp_attribute_t *a = ippFindAttribute(printer_attrs, name, IPP_TAG_ZERO);
      ippAttributeString(a, value, sizeof(value));
      v = a ? value : "0";
    }
    brj_enhance_set(&e, brj_enhance_values[i].name, v);
  }
  return e;
}

// Zero margins on a size the device prints borderless (its media-col-database
// has the same sizes as the model table).
static bool passthru_borderless(const pappl_media_col_t *mc) {
  const brj_media_size_t *sz = brj_model_find_size(brj_model_j470dw(),
                                                   mc->size_name);
  return margins_zero(mc) && sz && sz->borderless;
}

// Pass-through can't do what only our pipeline does; say so in the job log
// and message rather than drop it silently.
static void warn_passthru_ignored(pappl_job_t *job, brj_job_t *bj,
                                  pappl_pr_options_t *o, ipp_t *pattrs) {
  const char *type = o->media.type[0] ? o->media.type : NULL;
  const char *dev = brj_passthru_media_type(type);
  if (type && strcmp(type, dev) != 0)
    job_note(job, bj, "The printer's own rendering has no %s; using %s.", type,
             dev);
  if (margins_zero(&o->media) && !passthru_borderless(&o->media))
    job_note(job, bj,
             "The printer's own rendering can't print %s borderless; "
             "printing with borders.",
             o->media.size_name[0] ? o->media.size_name : "this size");
  char ignored[256] = "";
  if (vendor_is(o, pattrs, "brother-ink-save", "on"))
    strcat(ignored, ", ink-save");
  if (o->print_quality == IPP_QUALITY_DRAFT)
    strcat(ignored, ", draft quality (printing normal)");
  if (vendor_is(o, pattrs, "brother-quality", "photographic"))
    strcat(ignored, ", photographic quality");
  if (!vendor_is(o, pattrs, "brother-color-mode", "auto"))
    strcat(ignored, ", colour mode");
  if (vendor_is(o, pattrs, "brother-slow-drying", "on"))
    strcat(ignored, ", slow-drying paper");
  if (!vendor_is(o, pattrs, "brother-two-sided-mode", "normal"))
    strcat(ignored, ", two-sided mode");
  if (vendor_is(o, pattrs, "brother-color-enhancement", "on"))
    strcat(ignored, ", colour enhancement");
  if (vendor_is(o, pattrs, "brother-halftone", "dither"))
    strcat(ignored, ", dither");
  if (vendor_is(o, pattrs, "brother-transfer", "speed"))
    strcat(ignored, ", speed transfer");
  if (!vendor_is(o, pattrs, "brother-bidirectional", "auto"))
    strcat(ignored, ", bidirectional printing");
  if (ignored[0])
    job_note(job, bj, "Ignored by the printer's own rendering: %s.",
             ignored + 2);
}

static bool start_passthru(pappl_job_t *job, pappl_pr_options_t *o,
                           brj_job_t *bj, const char *host, int port,
                           const char *resource, int copies) {
  brj_passthru_cfg_t cfg = {
    .host = host, .port = port, .resource = resource,
    .spool_dir = brj_passthru_spool_dir,
    .max_attempts = 3, .retry_delay_ms = 10000,
    .canceled = job_canceled, .cancel_ctx = job,
  };
  brj_passthru_job_t pj = {
    .job_name = papplJobGetName(job),
    .user = papplJobGetUsername(job),
    .media = o->media.size_name[0] ? o->media.size_name : NULL,
    .media_type = o->media.type[0] ? o->media.type : NULL,
    .borderless = passthru_borderless(&o->media),
    .sides = sides_keyword(o->sides),
    .color_mode = o->header.cupsColorSpace == CUPS_CSPACE_SW ? "monochrome"
                                                             : "color",
    // The device supports only normal and high; PAPPL also offers draft.
    .quality = o->print_quality == IPP_QUALITY_HIGH ? IPP_QUALITY_HIGH
                                                     : IPP_QUALITY_NORMAL,
    .copies = copies,
  };
  bj->pt = brj_passthru_begin(&cfg, &pj);
  if (!bj->pt) {
    papplLogJob(job, PAPPL_LOGLEVEL_ERROR,
                "Unable to create pass-through spool in '%s'.", cfg.spool_dir);
    return false;
  }
  papplLogJob(job, PAPPL_LOGLEVEL_INFO, "Passing through to ipp://%s:%d%s.",
              host, port, resource);
  return true;
}

// The printer's own nozzle and droplet data, which Brother's Windows driver
// corrects plain paper with. Kept in the state directory and read again once
// a day; a printer that can't answer now only costs the correction.
static bool head_data(pappl_job_t *job, const char *host, brj_head_t *h) {
  static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
  if (!brj_use_head_data)
    return false;
  char path[1200], name[256];
  snprintf(name, sizeof(name), "%s", host);
  for (char *p = name; *p; p++)
    if (*p == '/')
      *p = '_';
  snprintf(path, sizeof(path), "%s/head-%s.pjl", brj_state_dir, name);

  pthread_mutex_lock(&mutex);
  struct stat st;
  time_t now = time(NULL);
  bool have = brj_head_load(path, h);
  bool fresh = have && stat(path, &st) == 0 && st.st_mtime <= now &&
               now - st.st_mtime < 24 * 60 * 60;
  if (!fresh && brj_head_may_ask(host, now) && brj_devlock_try(BRJ_DEV_PROBE)) {
    brj_head_t got;
    char *raw;
    bool ok = brj_head_query(host, brj_raw_port, 8000, &got, &raw,
                             job_canceled, job);
    brj_devlock_release();
    brj_head_asked(host, now, ok, papplJobIsCanceled(job));
    if (ok) {
      *h = got;
      have = true;
      if (!brj_head_save(path, raw))
        papplLogJob(job, PAPPL_LOGLEVEL_WARN,
                    "Unable to save the print head data in '%s'.", path);
      free(raw);
    }
  }
  pthread_mutex_unlock(&mutex);
  papplLogJob(job, PAPPL_LOGLEVEL_INFO, "Print head correction: %s.",
              have ? "from the printer" : "none, the printer sent no data");
  return have;
}

// Whether the page was turned from landscape the way Windows turns it. For
// pictures PAPPL (papplJobFilterImage) decides and turns before rstartjob, and
// leaves orientation_requested at portrait; this repeats its decision. Windows
// has nothing like reverse landscape.
static bool from_landscape(pappl_job_t *job, const pappl_pr_options_t *o, bool picture) {
  if (!picture)
    return o->orientation_requested == IPP_ORIENT_LANDSCAPE;
  int want = ippGetInteger(papplJobGetAttribute(job, "orientation-requested"), 0);
  pappl_pr_driver_data_t d;
  if (!want && papplPrinterGetDriverData(papplJobGetPrinter(job), &d))
    want = (int)d.orient_default;
  if (want && want != IPP_ORIENT_NONE)
    return want == IPP_ORIENT_LANDSCAPE;
  unsigned w, h;
  return o->header.cupsWidth < o->header.cupsHeight &&
         brj_picture_size(papplJobGetFilename(job), &w, &h) && w > h;
}

static bool rstartjob(pappl_job_t *job, pappl_pr_options_t *o,
                      pappl_device_t *device) {
  (void)device;
  pappl_printer_t *printer = papplJobGetPrinter(job);
  request_query(printer, true);
  char host[256], resource[256];
  int port;
  if (!brj_device_split_uri(papplPrinterGetDeviceURI(printer), host, sizeof(host),
                        &port, resource, sizeof(resource))) {
    papplLogJob(job, PAPPL_LOGLEVEL_ERROR, "Bad device URI '%s'.",
                papplPrinterGetDeviceURI(printer));
    return false;
  }
  // PAPPL streams raster input (PWG, URF) once: we (native) or the device
  // (pass-through) must make the copies. Pictures (JPEG, PNG) it renders
  // again for every copy: only the first is used, or two-sided copies would
  // share sheets.
  const char *format = papplJobGetFormat(job);
  bool picture = strcmp(format, "image/jpeg") == 0 ||
                 strcmp(format, "image/png") == 0;
  brj_job_t *bj = calloc(1, sizeof(*bj));
  if (!bj)
    return false;

  bj->first_page_only = picture;

  ipp_t *pattrs = papplPrinterGetDriverAttributes(printer);
  bool native = !vendor_is(o, pattrs, "brother-rendering", "printer");
  brj_hbp_request_t rq = {
    .media = o->media.size_name[0] ? o->media.size_name : NULL,
    .media_type = o->media.type[0] ? o->media.type : NULL,
    .sides = sides_keyword(o->sides),
    .color = o->header.cupsColorSpace != CUPS_CSPACE_SW &&
             o->header.cupsColorSpace != CUPS_CSPACE_W,
    .quality = o->print_quality,
    .photographic = vendor_is(o, pattrs, "brother-quality", "photographic"),
    .dither = vendor_is(o, pattrs, "brother-halftone", "dither"),
    .ink_save = vendor_is(o, pattrs, "brother-ink-save", "on"),
    .speed_transfer = vendor_is(o, pattrs, "brother-transfer", "speed"),
    .bidirectional = vendor_is(o, pattrs, "brother-bidirectional", "on")    ? BRJ_BIDI_ON
                     : vendor_is(o, pattrs, "brother-bidirectional", "off") ? BRJ_BIDI_OFF
                                                                            : BRJ_BIDI_AUTO,
    .color_mode = vendor_is(o, pattrs, "brother-color-mode", "natural") ? BRJ_COLORS_NATURAL
                  : vendor_is(o, pattrs, "brother-color-mode", "vivid") ? BRJ_COLORS_VIVID
                  : vendor_is(o, pattrs, "brother-color-mode", "none")  ? BRJ_COLORS_NONE
                                                                        : BRJ_COLORS_AUTO,
    .slow_drying = vendor_is(o, pattrs, "brother-slow-drying", "on"),
    .duplex_mode = vendor_is(o, pattrs, "brother-two-sided-mode", "1")   ? 1
                   : vendor_is(o, pattrs, "brother-two-sided-mode", "2") ? 2
                                                                         : 0,
    .enhance = vendor_is(o, pattrs, "brother-color-enhancement", "on"),
    .enhancement = vendor_enhancement(o, pattrs),
    .borderless = margins_zero(&o->media),
    .landscape = from_landscape(job, o, picture),
    .printer_colors = vendor_is(o, pattrs, "brother-color-match", "printer"),
  };
  if (vendor_is(o, pattrs, "brother-rendering", "auto")) {
    const char *reason;
    native = brj_auto_native(brj_model_j470dw(), &rq, &reason);
    papplLogJob(job, PAPPL_LOGLEVEL_INFO, "brother-rendering=auto: %s (%s).",
                native ? "native" : "printer", reason);
  }
  const brj_media_size_t *size =
      rq.media ? brj_model_find_size(brj_model_j470dw(), rq.media) : NULL;
  bool native_only = size && size->native_only;
  if (native_only && !native) {
    job_note(job, bj, "The printer's own rendering has no %s; printing natively.",
             rq.media);
    native = true;
  }
  brj_hbp_settings_t s;
  if (native && !native_raster_ok(&o->header)) {
    job_note(job, bj,
             "Raster (%u bpp, colour space %d, %ux%u dpi) can't be "
             "printed natively; passing through.",
             o->header.cupsBitsPerPixel, (int)o->header.cupsColorSpace,
             o->header.HWResolution[0], o->header.HWResolution[1]);
    native = false;
  }
  if (native) {
    char err[256] = "";
    if (!brj_hbp_resolve(brj_model_j470dw(), &rq, &s, err, sizeof(err))) {
      job_note(job, bj, "%s; passing through.", err);
      native = false;
    }
  }
  if (!native)
    warn_passthru_ignored(job, bj, o, pattrs);
  ippDelete(pattrs);
  if (!native && native_only) {
    papplLogJob(job, PAPPL_LOGLEVEL_ERROR, "Only native printing has %s.",
                rq.media);
    job_free(bj);
    return false;
  }

  if (native) {
    if (s.warning[0])
      job_note(job, bj, "%s", s.warning);
    brj_head_t head;
    bool have_head = s.exact && !s.jpeg && head_data(job, host, &head);
    brj_hbp_cfg_t cfg = {
      .head = have_head ? &head : NULL,
      .reuse_pages = true,
      .host = host, .port = brj_raw_port,
      .spool_dir = brj_hbp_spool_dir,
      .max_attempts = 3, .retry_delay_ms = 10000,
      .connect_timeout_ms = 60000,
      // The device stops reading while it waits for paper or a cleared
      // jam; give the owner time to fix it. Cancel still works meanwhile.
      .io_timeout_ms = 30 * 60 * 1000,
      .close_timeout_ms = brj_raw_close_timeout_ms,
      .canceled = job_canceled, .cancel_ctx = job,
    };
    // Whole documents one after the other unless the job asks for 1 1 2 2.
    ipp_attribute_t *order =
        papplJobGetAttribute(job, "multiple-document-handling");
    const char *way = order ? ippGetString(order, 0, NULL) : NULL;
    bool collate =
        !way || strcmp(way, "separate-documents-uncollated-copies") != 0;
    bj->hbp = brj_hbp_begin(&cfg, &s, o->copies, collate);
    if (!bj->hbp) {
      papplLogJob(job, PAPPL_LOGLEVEL_ERROR,
                  "Unable to create HBP spool in '%s'.", cfg.spool_dir);
      job_free(bj);
      return false;
    }
    papplLogJob(job, PAPPL_LOGLEVEL_INFO, "Native HBP to %s:%d (%s, %ux%u%s).",
                host, brj_raw_port, s.type->pwg,
                s.x_dpi, s.y_dpi, s.jpeg ? ", as JPEG" : "");
    const brj_enhance_t *e = &s.enhancement;
    if (s.enhance)
      papplLogJob(job, PAPPL_LOGLEVEL_INFO,
                  "Colour enhancement: density %d, white-balance %d, brightness %d, "
                  "contrast %d, red %d, green %d, blue %d.",
                  e->density, e->white_balance, e->brightness, e->contrast, e->red,
                  e->green, e->blue);
  } else if (!start_passthru(job, o, bj, host, port, resource, o->copies)) {
    job_free(bj);
    return false;
  }
  papplJobSetData(job, bj);
  return true;
}

static bool rstartpage(pappl_job_t *job, pappl_pr_options_t *o,
                       pappl_device_t *device, unsigned page) {
  (void)device;
  brj_job_t *bj = papplJobGetData(job);
  if (!bj || bj->failed)
    return false;
  bj->lines = 0;
  // Not `page`: PAPPL calls every copy of a picture page 0.
  bj->skip_page = bj->first_page_only && bj->pages_started > 0;
  bj->pages_started++;
  if (bj->skip_page)
    return true;
  // With print-scaling=none CUPS can send a wide raster for a landscape
  // PDF. Other clients already turn the pixels, regardless of the IPP
  // orientation. Leave PAPPL's input header intact while it streams rows.
  cups_page_header2_t feed = o->header;
  if (feed.cupsWidth > feed.cupsHeight && o->media.size_width < o->media.size_length) {
    unsigned bpp = feed.cupsBitsPerPixel / 8;
    if (!native_raster_ok(&feed) || feed.cupsColorOrder != CUPS_ORDER_CHUNKED ||
        !feed.cupsHeight || feed.cupsWidth > feed.cupsBytesPerLine / bpp)
      return job_fail(job, bj, "Can't turn landscape raster on page %u.", page + 1);
    feed.cupsWidth = o->header.cupsHeight;
    feed.cupsHeight = o->header.cupsWidth;
    feed.cupsBytesPerLine = feed.cupsWidth * bpp;
    feed.PageSize[0] = o->header.PageSize[1];
    feed.PageSize[1] = o->header.PageSize[0];
    feed.cupsPageSize[0] = o->header.cupsPageSize[1];
    feed.cupsPageSize[1] = o->header.cupsPageSize[0];
    bj->turned = calloc(feed.cupsHeight, feed.cupsBytesPerLine);
    if (!bj->turned)
      return job_fail(job, bj, "Out of memory turning page %u.", page + 1);
  }
  // PAPPL counts pages from 0; libbrj from 1 (and tracks sides itself).
  if (bj->hbp) {
    if (!brj_hbp_start_page(bj->hbp, &feed, page + 1))
      return job_fail(job, bj, "Unable to spool page %u for the printer.",
                      page + 1);
    if (bj->turned)
      brj_hbp_page_landscape(bj->hbp);
    return true;
  }
  bool at600 = feed.HWResolution[0] == 600 &&
               feed.HWResolution[1] == 600;
  bj->halve = at600 && brj_halve_header(&feed, &bj->half);
  if (at600 && !bj->halve)
    // The printer's IPP takes 300 dpi only; don't send what it can't print.
    return job_fail(job, bj,
                    "Can't reduce this 600 dpi raster (%u bpp) to 300 dpi for "
                    "the printer's own rendering.",
                    feed.cupsBitsPerPixel);
  bj->have_prev = false;
  const cups_page_header2_t *h = &feed;
  if (bj->halve) {
    // Every job from CUPS is 600 dpi, so this is no news for its message.
    if (bj->pages_started == 1)
      papplLogJob(job, PAPPL_LOGLEVEL_INFO,
                  "Reducing 600 dpi to 300 dpi for the printer's own rendering.");
    bj->full_width = feed.cupsWidth;
    bj->bpp = feed.cupsBitsPerPixel / 8;
    free(bj->prev);
    free(bj->out);
    bj->prev = malloc(feed.cupsBytesPerLine);
    bj->out = malloc(bj->half.cupsBytesPerLine);
    if (!bj->prev || !bj->out)
      return job_fail(job, bj, "Out of memory.");
    h = &bj->half;
  }
  return brj_passthru_start_page(bj->pt, h, page + 1) ||
         job_fail(job, bj, "Unable to spool page %u for the printer.",
                  page + 1);
}

// Writes half-res line y / 2 from the stored even line and `line` (or the
// stored line alone when `line` is NULL).
static bool halve_flush(brj_job_t *bj, const unsigned char *line) {
  brj_halve_line(bj->prev, line ? line : bj->prev, bj->full_width, bj->bpp,
                 bj->out);
  bj->have_prev = false;
  return brj_passthru_write_line(bj->pt, bj->prev_y / 2, bj->out);
}

static bool write_feed_line(pappl_job_t *job, brj_job_t *bj, unsigned y,
                            const unsigned char *line) {
  bool ok;
  if (bj->hbp)
    ok = brj_hbp_write_line(bj->hbp, y, line);
  else if (!bj->halve)
    ok = brj_passthru_write_line(bj->pt, y, line);
  else if (bj->have_prev && y / 2 != bj->prev_y / 2 && !halve_flush(bj, NULL))
    ok = false;
  else if (y % 2 == 0 || !bj->have_prev) {
    memcpy(bj->prev, line, bj->full_width * bj->bpp);
    bj->prev_y = y;
    bj->have_prev = true;
    ok = y % 2 == 0 || halve_flush(bj, NULL);
  } else
    ok = halve_flush(bj, line);
  return ok || job_fail(job, bj, "Unable to spool raster line %u.", y);
}

static bool rwriteline(pappl_job_t *job, pappl_pr_options_t *o,
                       pappl_device_t *device, unsigned y,
                       const unsigned char *line) {
  (void)device;
  brj_job_t *bj = papplJobGetData(job);
  if (!bj || bj->failed)
    return false;
  bj->lines++;
  if (bj->skip_page)
    return true;
  if (!bj->turned)
    return write_feed_line(job, bj, y, line);

  // Counterclockwise: input (x, y) goes to (y, width - 1 - x).
  const cups_page_header2_t *h = &o->header;
  if (y >= h->cupsHeight || y != bj->lines - 1)
    return job_fail(job, bj, "Unexpected landscape raster line %u.", y);
  unsigned bpp = h->cupsBitsPerPixel / 8;
  for (unsigned x = 0; x < h->cupsWidth; x++) {
    size_t pixel = (size_t)(h->cupsWidth - 1 - x) * h->cupsHeight + y;
    memcpy(bj->turned + pixel * bpp, line + x * bpp, bpp);
  }
  return true;
}

static bool rendpage(pappl_job_t *job, pappl_pr_options_t *o,
                     pappl_device_t *device, unsigned page) {
  (void)device;
  brj_job_t *bj = papplJobGetData(job);
  if (!bj || bj->failed)
    return false;
  // PAPPL skips the rest of a page cut short in a PWG stream and carries
  // on as if it were complete.
  if (bj->lines < o->header.cupsHeight && !job_canceled(job))
    return job_fail(job, bj,
                    "Page %u is incomplete (%u of %u lines); nothing was "
                    "sent to the printer.",
                    page + 1, bj->lines, o->header.cupsHeight);
  if (bj->turned) {
    size_t stride = (size_t)o->header.cupsHeight * (o->header.cupsBitsPerPixel / 8);
    for (unsigned y = 0; y < o->header.cupsWidth; y++)
      if (job_canceled(job) || !write_feed_line(job, bj, y, bj->turned + y * stride))
        return false;
    free(bj->turned);
    bj->turned = NULL;
  }
  bool ok;
  if (bj->skip_page)
    ok = true;
  else if (bj->hbp)
    ok = brj_hbp_end_page(bj->hbp);
  else
    ok = (!bj->halve || !bj->have_prev || halve_flush(bj, NULL)) &&
         brj_passthru_end_page(bj->pt);
  return ok || job_fail(job, bj, "Unable to spool page %u for the printer.",
                        page + 1);
}

// The message for a job handed off without a transport error.
static void publish_handoff(pappl_job_t *job, const brj_job_t *bj) {
  const char *handoff =
    bj->hbp ? "Sent to the printer. Check the device for physical completion."
            : "Sent to the printer.";
  if (bj->notes[0])
    papplJobSetMessage(job, "%s Changes: %s%s", handoff, bj->notes,
                       bj->notes_cut ? " More in the job log." : "");
  else if (bj->hbp)
    papplJobSetMessage(job, "%s", handoff);
}

static bool rendjob(pappl_job_t *job, pappl_pr_options_t *o,
                    pappl_device_t *device) {
  (void)o; (void)device;
  brj_job_t *bj = papplJobGetData(job);
  papplJobSetData(job, NULL);
  if (!bj)
    return false;
  bool ok = true;
  char err[512] = "";
  bool locked = false;
  // PAPPL calls rendjob to clean up after it aborts a raster job too: send
  // nothing then, and keep the error that ended the job.
  bool aborted = bj->failed || papplJobGetState(job) == IPP_JSTATE_ABORTED;
  if (!aborted && !job_canceled(job)) {
    locked = brj_devlock_try(BRJ_DEV_PRINT);
    if (!locked) {
      papplLogJob(job, PAPPL_LOGLEVEL_INFO, "Waiting for the scanner.");
      locked = brj_devlock_wait(BRJ_DEV_PRINT, job_canceled, job);
    }
    if (locked && job_canceled(job)) {
      brj_devlock_release();
      locked = false;
    }
  }

  if (locked) {
    if (bj->hbp)
      ok = brj_hbp_finish(bj->hbp, err, sizeof(err));
    else
      ok = brj_passthru_finish(bj->pt, err, sizeof(err));
    brj_devlock_release();
  } else if (bj->hbp) {
    brj_hbp_abort(bj->hbp);
  } else {
    brj_passthru_abort(bj->pt);
  }
  if (aborted) {
    papplLogJob(job, PAPPL_LOGLEVEL_INFO,
                "Job aborted before it was sent; spool discarded.");
    ok = false;
  } else if (err[0]) {
    // Transport errors and uncertain delivery outrank option notices.
    papplJobSetMessage(job, "%s", err);
    papplLogJob(job, ok ? PAPPL_LOGLEVEL_WARN : PAPPL_LOGLEVEL_ERROR, "%s", err);
  } else if (locked && !job_canceled(job)) {
    publish_handoff(job, bj);
  }
  job_free(bj);
  request_query(papplJobGetPrinter(job), true);
  return ok;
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
  bool seen;               // looked up since the last timer sweep began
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
      bool ok = brj_device_split_uri(todo[k].uri, host, sizeof(host), &port,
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
      slots[i].seen = true;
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
    free_slot->seen = true;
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
  // Every existing printer looks up its slot below; a slot nobody looked up
  // belonged to a deleted printer.
  pthread_mutex_lock(&slots_lock);
  for (size_t i = 0; i < MAX_SLOTS; i++)
    slots[i].seen = false;
  pthread_mutex_unlock(&slots_lock);
  papplSystemIteratePrinters(system, timer_printer, &query);
  pthread_mutex_lock(&slots_lock);
  for (size_t i = 0; i < MAX_SLOTS; i++)
    if (!slots[i].seen)
      slots[i].printer_id = 0;
  pthread_mutex_unlock(&slots_lock);
  return true;
}

static bool status_cb(pappl_printer_t *printer) {
  // Never block a client request on the network: ask for a fresh query;
  // this request sees the last applied values.
  request_query(printer, false);
  return true;
}
