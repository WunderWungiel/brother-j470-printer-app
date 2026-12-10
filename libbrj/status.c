// SPDX-License-Identifier: GPL-3.0-or-later
#include "status.h"

#include <stdio.h>
#include <string.h>

static void copy_str(char *dst, size_t dstsize, const char *src) {
  snprintf(dst, dstsize, "%s", src ? src : "");
}

// Copies value i of a string attribute, "" if absent.
static void copy_nth(ipp_t *response, const char *name, int i, char *dst,
                     size_t dstsize) {
  ipp_attribute_t *a = ippFindAttribute(response, name, IPP_TAG_ZERO);
  copy_str(dst, dstsize, (a && i < ippGetCount(a)) ? ippGetString(a, i, NULL) : NULL);
}

// Integer value i of an attribute, or `fallback` if absent.
static int int_nth(ipp_t *response, const char *name, int i, int fallback) {
  ipp_attribute_t *a = ippFindAttribute(response, name, IPP_TAG_INTEGER);
  return (a && i < ippGetCount(a)) ? ippGetInteger(a, i) : fallback;
}

bool brj_status_parse(ipp_t *response, brj_status_t *out) {
  memset(out, 0, sizeof(*out));
  if (!response)
    return false;

  ipp_attribute_t *state = ippFindAttribute(response, "printer-state", IPP_TAG_ENUM);
  if (!state)
    return false;
  out->state = (ipp_pstate_t)ippGetInteger(state, 0);

  ipp_attribute_t *reasons =
      ippFindAttribute(response, "printer-state-reasons", IPP_TAG_KEYWORD);
  size_t used = 0;
  for (int i = 0; reasons && i < ippGetCount(reasons); i++) {
    const char *r = ippGetString(reasons, i, NULL);
    if (!r || !*r || !strcmp(r, "none"))
      continue;
    size_t need = strlen(r) + (used ? 1 : 0);
    if (used + need >= sizeof(out->reasons))
      break; // drop reasons that don't fit whole
    snprintf(out->reasons + used, sizeof(out->reasons) - used, "%s%s",
             used ? "," : "", r);
    used += need;
  }

  ipp_attribute_t *names = ippFindAttribute(response, "marker-names", IPP_TAG_ZERO);
  int count = names ? ippGetCount(names) : 0;
  if (count > BRJ_MAX_MARKERS)
    count = BRJ_MAX_MARKERS;
  out->num_markers = (size_t)count;

  for (int i = 0; i < count; i++) {
    brj_marker_t *m = &out->markers[i];
    copy_nth(response, "marker-names", i, m->name, sizeof(m->name));
    copy_nth(response, "marker-colors", i, m->color, sizeof(m->color));
    copy_nth(response, "marker-types", i, m->type, sizeof(m->type));
    m->level = int_nth(response, "marker-levels", i, BRJ_LEVEL_UNKNOWN);
    if (m->level < 0 || m->level > 100)
      m->level = BRJ_LEVEL_UNKNOWN;
    m->low_level = int_nth(response, "marker-low-levels", i, 0);
  }
  return true;
}

bool brj_status_query(const char *host, int port, const char *resource,
                      int timeout_ms, brj_status_t *out) {
  static const char *const requested[] = {
      "printer-state", "printer-state-reasons", "marker-colors",
      "marker-high-levels", "marker-levels", "marker-low-levels",
      "marker-names", "marker-types"};

  memset(out, 0, sizeof(*out));
  http_t *http = httpConnect2(host, port, NULL, AF_UNSPEC,
                              HTTP_ENCRYPTION_IF_REQUESTED, 1, timeout_ms, NULL);
  if (!http)
    return false;
  httpSetTimeout(http, timeout_ms / 1000.0, NULL, NULL);

  char uri[1024];
  httpAssembleURI(HTTP_URI_CODING_ALL, uri, sizeof(uri), "ipp", NULL, host,
                  port, resource);

  ipp_t *req = ippNewRequest(IPP_OP_GET_PRINTER_ATTRIBUTES);
  ippAddString(req, IPP_TAG_OPERATION, IPP_TAG_URI, "printer-uri", NULL, uri);
  ippAddStrings(req, IPP_TAG_OPERATION, IPP_TAG_KEYWORD, "requested-attributes",
                (int)(sizeof(requested) / sizeof(requested[0])), NULL, requested);

  ipp_t *resp = cupsDoRequest(http, req, resource); // frees req
  bool ok = resp && cupsLastError() <= IPP_STATUS_OK_EVENTS_COMPLETE &&
            brj_status_parse(resp, out);
  ippDelete(resp);
  httpClose(http);
  return ok;
}
