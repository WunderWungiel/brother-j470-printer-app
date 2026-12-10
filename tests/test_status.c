// SPDX-License-Identifier: GPL-3.0-or-later
#include "test.h"
#include "status.h"

static void add_strings(ipp_t *r, ipp_tag_t tag, const char *name, int n,
                        const char *const *v) {
  ippAddStrings(r, IPP_TAG_PRINTER, tag, name, n, NULL, v);
}

// Response shaped like the live device: markers M, C, Y, BK.
static ipp_t *live_response(void) {
  static const char *const names[] = {"M", "C", "Y", "BK"};
  static const char *const colors[] = {"#FF00FF", "#00FFFF", "#FFFF00", "#000000"};
  static const char *const types[] = {"inkCartridge", "inkCartridge",
                                      "inkCartridge", "inkCartridge"};
  static const int levels[] = {51, 30, 33, 39};
  static const int lows[] = {17, 17, 17, 18};
  ipp_t *r = ippNew();
  ippAddInteger(r, IPP_TAG_PRINTER, IPP_TAG_ENUM, "printer-state", IPP_PSTATE_IDLE);
  ippAddString(r, IPP_TAG_PRINTER, IPP_TAG_KEYWORD, "printer-state-reasons", NULL, "none");
  add_strings(r, IPP_TAG_NAME, "marker-names", 4, names);
  add_strings(r, IPP_TAG_NAME, "marker-colors", 4, colors);
  add_strings(r, IPP_TAG_KEYWORD, "marker-types", 4, types);
  ippAddIntegers(r, IPP_TAG_PRINTER, IPP_TAG_INTEGER, "marker-levels", 4, levels);
  ippAddIntegers(r, IPP_TAG_PRINTER, IPP_TAG_INTEGER, "marker-low-levels", 4, lows);
  return r;
}

TEST(status_live_shape) {
  ipp_t *r = live_response();
  brj_status_t s;
  bool ok = brj_status_parse(r, &s);
  ippDelete(r);
  ASSERT_TRUE(ok);
  ASSERT_EQ_INT(s.state, IPP_PSTATE_IDLE);
  ASSERT_EQ_INT(s.num_markers, 4);
  ASSERT_EQ_STR(s.markers[3].name, "BK");
  ASSERT_EQ_STR(s.markers[0].color, "#FF00FF");
  ASSERT_EQ_STR(s.markers[0].type, "inkCartridge");
  ASSERT_EQ_INT(s.markers[0].level, 51);
  ASSERT_EQ_INT(s.markers[3].level, 39);
  ASSERT_EQ_INT(s.markers[3].low_level, 18);
}

TEST(status_unknown_levels) {
  static const char *const names[] = {"M", "C"};
  static const int levels[] = {-1, -3};
  ipp_t *r = ippNew();
  ippAddInteger(r, IPP_TAG_PRINTER, IPP_TAG_ENUM, "printer-state", IPP_PSTATE_IDLE);
  add_strings(r, IPP_TAG_NAME, "marker-names", 2, names);
  ippAddIntegers(r, IPP_TAG_PRINTER, IPP_TAG_INTEGER, "marker-levels", 2, levels);
  brj_status_t s;
  bool ok = brj_status_parse(r, &s);
  ippDelete(r);
  ASSERT_TRUE(ok);
  ASSERT_EQ_INT(s.num_markers, 2);
  ASSERT_EQ_INT(s.markers[0].level, BRJ_LEVEL_UNKNOWN);
  ASSERT_EQ_INT(s.markers[1].level, BRJ_LEVEL_UNKNOWN);
}

TEST(status_extra_marker) {
  static const char *const names[] = {"a", "b", "c", "d", "e", "f", "g", "h", "i"};
  static const int levels[] = {1, 2, 3, 4, 5, 6, 7, 8, 9};
  ipp_t *r = ippNew();
  ippAddInteger(r, IPP_TAG_PRINTER, IPP_TAG_ENUM, "printer-state", IPP_PSTATE_IDLE);
  add_strings(r, IPP_TAG_NAME, "marker-names", 9, names);
  ippAddIntegers(r, IPP_TAG_PRINTER, IPP_TAG_INTEGER, "marker-levels", 9, levels);
  brj_status_t s;
  bool ok = brj_status_parse(r, &s);
  ippDelete(r);
  ASSERT_TRUE(ok);
  ASSERT_EQ_INT(s.num_markers, BRJ_MAX_MARKERS);
  ASSERT_EQ_STR(s.markers[7].name, "h");
  ASSERT_EQ_INT(s.markers[7].level, 8);
}

TEST(status_reasons) {
  static const char *const reasons[] = {"media-empty-error", "cover-open"};
  ipp_t *r = ippNew();
  ippAddInteger(r, IPP_TAG_PRINTER, IPP_TAG_ENUM, "printer-state", IPP_PSTATE_STOPPED);
  add_strings(r, IPP_TAG_KEYWORD, "printer-state-reasons", 2, reasons);
  brj_status_t s;
  bool ok = brj_status_parse(r, &s);
  ippDelete(r);
  ASSERT_TRUE(ok);
  ASSERT_EQ_INT(s.state, IPP_PSTATE_STOPPED);
  ASSERT_EQ_STR(s.reasons, "media-empty-error,cover-open");
  ASSERT_EQ_INT(s.num_markers, 0);

  r = live_response(); // reasons = none
  ok = brj_status_parse(r, &s);
  ippDelete(r);
  ASSERT_TRUE(ok);
  ASSERT_EQ_STR(s.reasons, "");
}

TEST(status_mismatched_counts) {
  static const char *const names[] = {"M", "C", "Y", "BK"};
  static const int levels[] = {51, 30, 33};
  ipp_t *r = ippNew();
  ippAddInteger(r, IPP_TAG_PRINTER, IPP_TAG_ENUM, "printer-state", IPP_PSTATE_IDLE);
  add_strings(r, IPP_TAG_NAME, "marker-names", 4, names);
  ippAddIntegers(r, IPP_TAG_PRINTER, IPP_TAG_INTEGER, "marker-levels", 3, levels);
  brj_status_t s;
  bool ok = brj_status_parse(r, &s);
  ippDelete(r);
  ASSERT_TRUE(ok);
  ASSERT_EQ_INT(s.num_markers, 4);
  ASSERT_EQ_INT(s.markers[2].level, 33);
  ASSERT_EQ_INT(s.markers[3].level, BRJ_LEVEL_UNKNOWN);
  ASSERT_EQ_STR(s.markers[3].color, "");
}

TEST(status_missing_state) {
  ipp_t *r = live_response();
  ippDeleteAttribute(r, ippFindAttribute(r, "printer-state", IPP_TAG_ENUM));
  brj_status_t s;
  bool ok = brj_status_parse(r, &s);
  ippDelete(r);
  ASSERT_TRUE(!ok);
}

RUN_TESTS()
