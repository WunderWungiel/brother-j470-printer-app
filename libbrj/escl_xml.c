// SPDX-License-Identifier: GPL-3.0-or-later
#include "escl_xml.h"

#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <libxml/parser.h>
#include <libxml/tree.h>

// Older versions lack the flag. They load no external entities either, since
// we never ask for substitution or DTDs; test_escl_xml.c checks this.
#if LIBXML_VERSION < 21300
#define NO_XXE 0
#else
#define NO_XXE XML_PARSE_NO_XXE
#endif

#define XML_HEADER "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
#define XML_NS " xmlns:pwg=\"http://www.pwg.org/schemas/2010/12/sm\"" \
               " xmlns:scan=\"http://schemas.hp.com/imaging/escl/2011/05/03\""
#define VERSION_XML "<pwg:Version>2.63</pwg:Version>"

static const char *const modes[] = {
  [BRJ_SCAN_COLOR] = "RGB24",
  [BRJ_SCAN_GRAY] = "Grayscale8",
  [BRJ_SCAN_LINEART] = "BlackAndWhite1",
};

const char *brj_escl_format_mime(brj_escl_format_t f) {
  return f == BRJ_ESCL_JPEG ? "image/jpeg" : "image/png";
}

// Convert between hundredths of a millimetre and 1/300 inch.
static int escl_units(int mm100) { return (int)(((int64_t)mm100 * 300 + 1270) / 2540); }
static int64_t mm100(int units) { return ((int64_t)units * 2540 + 150) / 300; }

static bool named(const xmlNode *node, const char *name) {
  return node && node->type == XML_ELEMENT_NODE && xmlStrEqual(node->name, BAD_CAST name);
}

static const xmlNode *child(const xmlNode *parent, const char *name) {
  for (const xmlNode *n = parent->children; n; n = n->next)
    if (named(n, name))
      return n;
  return NULL;
}

static xmlChar *value(const xmlNode *node) {
  // Reject nested elements in scalar settings.
  for (const xmlNode *n = node->children; n; n = n->next)
    if (n->type == XML_ELEMENT_NODE)
      return NULL;
  xmlChar *raw = xmlNodeGetContent(node);
  if (!raw)
    return NULL;
  const char *text = (const char *)raw;
  const char *whitespace = " \t\r\n";
  size_t start = strspn(text, whitespace);
  size_t end = strlen(text);
  while (end > start && strchr(whitespace, text[end - 1]))
    end--;
  memmove(raw, raw + start, end - start);
  raw[end - start] = '\0';
  return raw;
}

// Match a scalar against a list of supported values.
static int choice(const xmlNode *node, const char *const *values, size_t count) {
  xmlChar *text = value(node);
  int match = -1;
  for (size_t i = 0; i < count; i++) {
    if (xmlStrEqual(text, BAD_CAST values[i])) {
      match = (int)i;
      break;
    }
  }
  xmlFree(text);
  return match;
}

static int number(const xmlNode *parent, const char *name, int fallback) {
  const xmlNode *node = child(parent, name);
  if (!node)
    return fallback;
  xmlChar *text = value(node);
  if (!text)
    return -1;
  const char *start = (const char *)text;
  char *end;
  errno = 0;
  long n = strtol(start, &end, 10);
  int result = errno || end == start || *end || n < 0 || n > INT_MAX ? -1 : (int)n;
  xmlFree(text);
  return result;
}

static const char *parse_region(const xmlNode *root, const brj_scan_caps_t *caps, int length,
                                brj_scan_area_t *area) {
  const xmlNode *regions = child(root, "ScanRegions");
  const xmlNode *region = regions ? child(regions, "ScanRegion") : NULL;
  if (!region)
    return NULL;
  for (const xmlNode *n = region->next; n; n = n->next)
    if (named(n, "ScanRegion"))
      return "only one ScanRegion is supported";

  const xmlNode *units = child(region, "ContentRegionUnits");
  const char *const supported_units[] = {"escl:ThreeHundredthsOfInches"};
  if (units && choice(units, supported_units, 1) < 0)
    return "unsupported ContentRegionUnits";
  int x = number(region, "XOffset", 0), y = number(region, "YOffset", 0);
  int w = number(region, "Width", -1), h = number(region, "Height", -1);
  if (x < 0 || y < 0 || w <= 0 || h <= 0)
    return "ScanRegion needs nonnegative offsets and positive width and height";

  int max_w = escl_units(caps->max_width), max_h = escl_units(length);
  int64_t right = (int64_t)x + w, bottom = (int64_t)y + h;
  if (x <= 1 && y <= 1 && llabs(right - max_w) <= 1 && llabs(bottom - max_h) <= 1)
    return NULL; // whole source, allowing the client's unit rounding
  if (x >= max_w || y >= max_h)
    return "ScanRegion starts outside the source";
  // Check rounded sums too, since the low-level converter adds these as ints.
  int64_t x_mm = mm100(x), y_mm = mm100(y), w_mm = mm100(w), h_mm = mm100(h);
  if (x_mm + w_mm > INT_MAX || y_mm + h_mm > INT_MAX)
    return "ScanRegion is too large";
  *area = (brj_scan_area_t){(int)x_mm, (int)y_mm, (int)w_mm, (int)h_mm};
  return NULL;
}

static const char *parse_values(const xmlNode *root, const brj_model_t *m,
                                brj_escl_settings_t *settings) {
  brj_scan_request_t *rq = &settings->rq;
  const xmlNode *node = child(root, "InputSource");
  if (node) {
    const char *const sources[] = {"Platen", "Feeder"};
    int source = choice(node, sources, 2);
    if (source < 0)
      return "unsupported InputSource";
    rq->source = source == 0 ? BRJ_SCAN_SRC_FLATBED : BRJ_SCAN_SRC_ADF;
  }

  node = child(root, "ColorMode");
  if (node) {
    int mode = choice(node, modes, sizeof modes / sizeof modes[0]);
    if (mode < 0)
      return "unsupported ColorMode";
    rq->mode = (brj_scan_mode_t)mode;
  }

  int xdpi = number(root, "XResolution", rq->dpi);
  int ydpi = number(root, "YResolution", rq->dpi);
  if (xdpi <= 0 || ydpi <= 0 || xdpi != ydpi)
    return "XResolution and YResolution must be equal positive integers";
  rq->dpi = xdpi;

  node = child(root, "DocumentFormatExt");
  if (!node)
    node = child(root, "DocumentFormat");
  if (node) {
    const char *const formats[] = {brj_escl_format_mime(BRJ_ESCL_PNG),
                                  brj_escl_format_mime(BRJ_ESCL_JPEG)};
    int format = choice(node, formats, 2);
    if (format < 0)
      return "unsupported DocumentFormat";
    settings->format = (brj_escl_format_t)format;
  }
  if (rq->mode == BRJ_SCAN_LINEART && settings->format == BRJ_ESCL_JPEG)
    return "BlackAndWhite1 requires image/png";

  node = child(root, "Duplex");
  const char *const true_values[] = {"true", "1"};
  if (node && choice(node, true_values, 2) >= 0)
    return "Duplex is not supported";

  if (!m->scan)
    return "this model has no scanner";
  if (m->scan->profile != BRJ_SCAN_PROFILE_COMPAT) {
    rq->brightness = number(root, "Brightness", rq->brightness);
    rq->contrast = number(root, "Contrast", rq->contrast);
    if (rq->source == BRJ_SCAN_SRC_ADF)
      return parse_region(root, m->scan, m->scan->adf_max_length, &rq->area);
  }
  // Compat scans whole feeder pages and ignores a region there.
  if (rq->source == BRJ_SCAN_SRC_FLATBED)
    return parse_region(root, m->scan, m->scan->flatbed_max_length, &rq->area);
  return NULL;
}

int brj_escl_parse_settings(const brj_model_t *m, const char *xml, size_t len,
                            brj_escl_settings_t *out, char *err, size_t errlen) {
  if (errlen)
    err[0] = '\0';
  xmlDocPtr doc = NULL;
  if (xml && len && len <= INT_MAX)
    doc = xmlReadMemory(xml, (int)len, NULL, NULL, XML_PARSE_NONET | XML_PARSE_NOBLANKS |
                       NO_XXE | XML_PARSE_NOERROR | XML_PARSE_NOWARNING);
  const xmlNode *root = doc ? xmlDocGetRootElement(doc) : NULL;
  if (!doc || doc->intSubset || doc->extSubset || !named(root, "ScanSettings")) {
    xmlFreeDoc(doc);
    snprintf(err, errlen, "expected a ScanSettings XML document without a DTD");
    return 400;
  }

  brj_escl_settings_t settings = {.format = BRJ_ESCL_PNG};
  brj_scan_request_default(&settings.rq);
  settings.rq.source = BRJ_SCAN_SRC_FLATBED;
  const char *why = parse_values(root, m, &settings);
  xmlFreeDoc(doc);
  if (why) {
    snprintf(err, errlen, "%s", why);
    return 409;
  }
  if (!brj_scan_request_check(m, &settings.rq, err, errlen))
    return 409;
  *out = settings;
  return 0;
}

typedef struct {
  char *text;
  size_t len, cap;
  bool failed;
} xml_buf_t;

static void append(xml_buf_t *b, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

static void append(xml_buf_t *b, const char *fmt, ...) {
  if (b->failed)
    return;
  for (;;) {
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(b->text ? b->text + b->len : NULL, b->cap - b->len, fmt, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= SIZE_MAX - b->len)
      break;
    if ((size_t)n < b->cap - b->len) {
      b->len += (size_t)n;
      return;
    }
    size_t needed = b->len + (size_t)n + 1;
    size_t cap = b->cap > SIZE_MAX / 2 ? SIZE_MAX : b->cap * 2;
    if (cap < 512)
      cap = 512;
    if (cap < needed)
      cap = needed;
    char *text = realloc(b->text, cap);
    if (!text)
      break;
    b->text = text;
    b->cap = cap;
  }
  b->failed = true;
}

static void escape(xml_buf_t *b, const char *text) {
  for (; *text && !b->failed; text++) {
    switch (*text) {
    case '&': append(b, "&amp;"); break;
    case '<': append(b, "&lt;"); break;
    case '>': append(b, "&gt;"); break;
    default: append(b, "%c", *text); break;
    }
  }
}

static char *take_xml(xml_buf_t *b) {
  if (!b->failed)
    return b->text;
  free(b->text);
  return NULL;
}

static void source_caps(xml_buf_t *b, const brj_scan_caps_t *caps, int length) {
  // The scan protocol aligns widths to 16 pixels and eSCL uses a 16-unit minimum.
  append(b, "<scan:MinWidth>16</scan:MinWidth><scan:MaxWidth>%d</scan:MaxWidth>"
            "<scan:MinHeight>16</scan:MinHeight><scan:MaxHeight>%d</scan:MaxHeight>"
            "<scan:MaxScanRegions>1</scan:MaxScanRegions>",
         escl_units(caps->max_width), escl_units(length));
  int optical = caps->resolutions[caps->num_resolutions - 1];
  append(b, "<scan:MaxOpticalXResolution>%d</scan:MaxOpticalXResolution>"
            "<scan:MaxOpticalYResolution>%d</scan:MaxOpticalYResolution>", optical, optical);
  append(b, "<scan:SettingProfiles><scan:SettingProfile><scan:ColorModes>");
  for (size_t i = 0; i < sizeof modes / sizeof modes[0]; i++)
    append(b, "<scan:ColorMode>%s</scan:ColorMode>", modes[i]);
  append(b, "</scan:ColorModes><scan:ColorSpaces><scan:ColorSpace>sRGB</scan:ColorSpace>"
            "</scan:ColorSpaces><scan:DocumentFormats>");
  for (int format = BRJ_ESCL_PNG; format <= BRJ_ESCL_JPEG; format++) {
    const char *mime = brj_escl_format_mime((brj_escl_format_t)format);
    append(b, "<pwg:DocumentFormat>%s</pwg:DocumentFormat>"
              "<scan:DocumentFormatExt>%s</scan:DocumentFormatExt>", mime, mime);
  }
  append(b, "</scan:DocumentFormats><scan:SupportedResolutions><scan:DiscreteResolutions>");
  for (size_t i = 0; i < caps->num_resolutions; i++)
    append(b, "<scan:DiscreteResolution><scan:XResolution>%d</scan:XResolution>"
              "<scan:YResolution>%d</scan:YResolution></scan:DiscreteResolution>",
           caps->resolutions[i], caps->resolutions[i]);
  append(b, "</scan:DiscreteResolutions></scan:SupportedResolutions>"
            "<scan:SupportedIntents><scan:Intent>Document</scan:Intent>"
            "<scan:Intent>TextAndGraphic</scan:Intent><scan:Intent>Photo</scan:Intent>"
            "<scan:Intent>Preview</scan:Intent></scan:SupportedIntents>"
            "</scan:SettingProfile></scan:SettingProfiles>");
}

char *brj_escl_caps_xml(const brj_model_t *m, const char *uuid, const char *admin_uri) {
  xml_buf_t b = {0};
  append(&b, XML_HEADER "<scan:ScannerCapabilities" XML_NS ">" VERSION_XML
             "<pwg:MakeAndModel>");
  escape(&b, m->make_and_model);
  append(&b, "</pwg:MakeAndModel><scan:UUID>");
  escape(&b, uuid);
  append(&b, "</scan:UUID><scan:AdminURI>");
  escape(&b, admin_uri);
  append(&b, "</scan:AdminURI>");
  if (m->scan && m->scan->num_resolutions) {
    append(&b, "<scan:Platen><scan:PlatenInputCaps>");
    source_caps(&b, m->scan, m->scan->flatbed_max_length);
    append(&b, "</scan:PlatenInputCaps></scan:Platen>"
               "<scan:Adf><scan:AdfSimplexInputCaps>");
    source_caps(&b, m->scan, m->scan->adf_max_length);
    append(&b, "</scan:AdfSimplexInputCaps><scan:FeederCapacity>20</scan:FeederCapacity>"
               "</scan:Adf>");
  }
  if (m->scan && m->scan->profile != BRJ_SCAN_PROFILE_COMPAT) {
    static const char *const adjust[] = {"Brightness", "Contrast"};
    for (int i = 0; i < 2; i++)
      append(&b, "<scan:%sSupport><scan:Min>0</scan:Min><scan:Max>100</scan:Max>"
                 "<scan:Normal>50</scan:Normal><scan:Step>1</scan:Step></scan:%sSupport>",
             adjust[i], adjust[i]);
  }
  append(&b, "</scan:ScannerCapabilities>");
  return take_xml(&b);
}

char *brj_escl_status_xml(const brj_escl_status_t *st) {
  static const char *const states[] = {"Idle", "Processing", "Down"};
  static const char *const job_states[] = {"Processing", "Completed", "Aborted", "Canceled"};
  static const char *const job_reasons[] = {
    "JobScanning", "JobCompletedSuccessfully", "AbortedBySystem", "JobCanceledByUser",
  };
  xml_buf_t b = {0};
  append(&b, XML_HEADER "<scan:ScannerStatus" XML_NS ">" VERSION_XML
             "<pwg:State>%s</pwg:State>", states[st->state]);
  if (st->adf != BRJ_ESCL_ADF_UNKNOWN)
    append(&b, "<scan:AdfState>%s</scan:AdfState>",
           st->adf == BRJ_ESCL_ADF_LOADED ? "ScannerAdfLoaded" : "ScannerAdfEmpty");
  append(&b, "<scan:Jobs>");
  const brj_escl_job_info_t *j = st->job;
  if (j) {
    append(&b, "<scan:JobInfo><pwg:JobUri>/eSCL/ScanJobs/");
    escape(&b, j->uuid);
    append(&b, "</pwg:JobUri><pwg:JobUuid>");
    escape(&b, j->uuid);
    append(&b, "</pwg:JobUuid><scan:Age>%u</scan:Age>"
               "<scan:ImagesCompleted>%u</scan:ImagesCompleted>"
               "<scan:ImagesToTransfer>%u</scan:ImagesToTransfer>"
               "<pwg:JobState>%s</pwg:JobState><pwg:JobStateReasons>"
               "<pwg:JobStateReason>%s</pwg:JobStateReason></pwg:JobStateReasons></scan:JobInfo>",
           j->age_s, j->images_completed, j->images_to_transfer,
           job_states[j->state], job_reasons[j->state]);
  }
  append(&b, "</scan:Jobs></scan:ScannerStatus>");
  return take_xml(&b);
}
