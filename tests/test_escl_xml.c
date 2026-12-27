// SPDX-License-Identifier: GPL-3.0-or-later
#define _POSIX_C_SOURCE 200809L
#include "escl_xml.h"
#include "test.h"

#include <libxml/parser.h>
#include <libxml/xpath.h>
#include <libxml/xpathInternals.h>
#include <stdlib.h>
#include <time.h>

#define SCAN_NS "http://schemas.hp.com/imaging/escl/2011/05/03"
#define PWG_NS "http://www.pwg.org/schemas/2010/12/sm"
#define SETTINGS_OPEN "<scan:ScanSettings xmlns:scan='" SCAN_NS "' xmlns:pwg='" PWG_NS "'>"
#define SETTINGS_CLOSE "</scan:ScanSettings>"
#define REGION(x, y, w, h) \
  "<pwg:ScanRegions><pwg:ScanRegion>" \
  "<pwg:ContentRegionUnits>escl:ThreeHundredthsOfInches</pwg:ContentRegionUnits>" \
  "<pwg:XOffset>" x "</pwg:XOffset><pwg:YOffset>" y "</pwg:YOffset>" \
  "<pwg:Width>" w "</pwg:Width><pwg:Height>" h "</pwg:Height>" \
  "</pwg:ScanRegion></pwg:ScanRegions>"

static const char uuid[] = "12345678-9abc-4def-8123-456789abcdef";

static xmlChar *xpath(char *xml, const char *expression) {
  if (!xml)
    return NULL;
  xmlDocPtr doc = xmlReadMemory(xml, (int)strlen(xml), NULL, NULL, XML_PARSE_NONET);
  free(xml);
  if (!doc)
    return NULL;
  xmlXPathContextPtr ctx = xmlXPathNewContext(doc);
  xmlChar *result = NULL;
  if (ctx && xmlXPathRegisterNs(ctx, BAD_CAST "scan", BAD_CAST SCAN_NS) == 0 &&
      xmlXPathRegisterNs(ctx, BAD_CAST "pwg", BAD_CAST PWG_NS) == 0) {
    xmlXPathObjectPtr obj = xmlXPathEvalExpression(BAD_CAST expression, ctx);
    if (obj) {
      result = xmlXPathCastToString(obj);
      xmlXPathFreeObject(obj);
    }
  }
  xmlXPathFreeContext(ctx);
  xmlFreeDoc(doc);
  return result;
}

#define ASSERT_XPATH(xml, expr, expected) do { \
  xmlChar *actual = xpath(xml, expr); \
  bool matches = actual && strcmp((const char *)actual, expected) == 0; \
  if (!matches) \
    fprintf(stderr, "%s returned %s, expected %s\n", expr, \
            actual ? (const char *)actual : "(null)", expected); \
  xmlFree(actual); \
  ASSERT_TRUE(matches); \
} while (0)

static char *caps(void) {
  return brj_escl_caps_xml(brj_model_j470dw(), uuid, "http://localhost:8000/?x=1&y=2");
}

#define RES "//scan:DiscreteResolution"
#define XRES "/scan:XResolution"

TEST(caps_lists_native_resolutions) {
  static const char *const dpi[] = {"100", "150", "200", "300", "400", "600"};
  static const char *const sources[] = {"//scan:Platen", "//scan:Adf"};
  for (size_t s = 0; s < sizeof sources / sizeof sources[0]; s++) {
    char expr[160];
    snprintf(expr, sizeof expr, "count(%s" RES ")", sources[s]);
    ASSERT_XPATH(caps(), expr, "6");
    for (size_t i = 0; i < sizeof dpi / sizeof dpi[0]; i++) {
      snprintf(expr, sizeof expr, "(%s" RES ")[%zu]" XRES, sources[s], i + 1);
      ASSERT_XPATH(caps(), expr, dpi[i]);
    }
  }
}

TEST(caps_extents) {
  ASSERT_XPATH(caps(), "//scan:Platen//scan:MaxWidth", "2480");
  ASSERT_XPATH(caps(), "//scan:Platen//scan:MaxHeight", "3484");
  ASSERT_XPATH(caps(), "//scan:Platen//scan:MinWidth", "16");
  ASSERT_XPATH(caps(), "//scan:Adf//scan:MaxHeight", "4200");
  ASSERT_XPATH(caps(), "//scan:Adf//scan:FeederCapacity", "20");
  ASSERT_XPATH(caps(), "count(//scan:AdfDuplexInputCaps)", "0");
  ASSERT_XPATH(caps(), "//pwg:MakeAndModel", "Brother MFC-J470DW");
  ASSERT_XPATH(caps(), "//scan:UUID", uuid);
  ASSERT_XPATH(caps(), "//scan:AdminURI", "http://localhost:8000/?x=1&y=2");
}

TEST(caps_modes_and_formats) {
  static const char *const sources[] = {"//scan:Platen", "//scan:Adf"};
  static const char *const modes[] = {"RGB24", "Grayscale8", "BlackAndWhite1"};
  static const char *const formats[] = {"image/png", "image/jpeg"};
  for (size_t s = 0; s < sizeof sources / sizeof sources[0]; s++) {
    char expr[160];
    for (size_t i = 0; i < sizeof modes / sizeof modes[0]; i++) {
      snprintf(expr, sizeof expr, "count(%s//scan:ColorMode[.='%s'])", sources[s], modes[i]);
      ASSERT_XPATH(caps(), expr, "1");
    }
    for (size_t i = 0; i < sizeof formats / sizeof formats[0]; i++) {
      snprintf(expr, sizeof expr, "count(%s//pwg:DocumentFormat[.='%s'])", sources[s], formats[i]);
      ASSERT_XPATH(caps(), expr, "1");
      snprintf(expr, sizeof expr, "count(%s//scan:DocumentFormatExt[.='%s'])", sources[s],
               formats[i]);
      ASSERT_XPATH(caps(), expr, "1");
    }
  }
}

TEST(status_idle_no_job) {
  const brj_escl_status_t st = {.state = BRJ_ESCL_IDLE, .adf = BRJ_ESCL_ADF_UNKNOWN};
  ASSERT_XPATH(brj_escl_status_xml(&st), "//pwg:State", "Idle");
  ASSERT_XPATH(brj_escl_status_xml(&st), "count(//scan:AdfState)", "0");
  ASSERT_XPATH(brj_escl_status_xml(&st), "count(//scan:JobInfo)", "0");
  ASSERT_XPATH(brj_escl_status_xml(&st), "count(//scan:Jobs)", "1");
}

TEST(status_processing_with_job) {
  brj_escl_job_info_t job = {
    .state = BRJ_ESCL_JOB_PROCESSING, .age_s = 9, .images_completed = 2,
    .images_to_transfer = 1,
  };
  memcpy(job.uuid, uuid, sizeof uuid);
  const brj_escl_status_t st = {.state = BRJ_ESCL_PROCESSING, .adf = BRJ_ESCL_ADF_LOADED,
                                .job = &job};
  ASSERT_XPATH(brj_escl_status_xml(&st), "//pwg:State", "Processing");
  ASSERT_XPATH(brj_escl_status_xml(&st), "//scan:AdfState", "ScannerAdfLoaded");
  ASSERT_XPATH(brj_escl_status_xml(&st), "count(//scan:JobInfo)", "1");
  ASSERT_XPATH(brj_escl_status_xml(&st), "//pwg:JobUri",
               "/eSCL/ScanJobs/12345678-9abc-4def-8123-456789abcdef");
  ASSERT_XPATH(brj_escl_status_xml(&st), "//pwg:JobUuid", uuid);
  ASSERT_XPATH(brj_escl_status_xml(&st), "//scan:Age", "9");
  ASSERT_XPATH(brj_escl_status_xml(&st), "//scan:ImagesCompleted", "2");
  ASSERT_XPATH(brj_escl_status_xml(&st), "//scan:ImagesToTransfer", "1");
  ASSERT_XPATH(brj_escl_status_xml(&st), "//pwg:JobState", "Processing");
  ASSERT_XPATH(brj_escl_status_xml(&st), "//pwg:JobStateReason", "JobScanning");

  job.state = BRJ_ESCL_JOB_COMPLETED;
  ASSERT_XPATH(brj_escl_status_xml(&st), "//pwg:JobStateReason", "JobCompletedSuccessfully");
  job.state = BRJ_ESCL_JOB_ABORTED;
  ASSERT_XPATH(brj_escl_status_xml(&st), "//pwg:JobStateReason", "AbortedBySystem");
  job.state = BRJ_ESCL_JOB_CANCELED;
  ASSERT_XPATH(brj_escl_status_xml(&st), "//pwg:JobStateReason", "JobCanceledByUser");
}

TEST(status_down_adf_empty) {
  const brj_escl_status_t st = {.state = BRJ_ESCL_DOWN, .adf = BRJ_ESCL_ADF_EMPTY};
  ASSERT_XPATH(brj_escl_status_xml(&st), "//pwg:State", "Down");
  ASSERT_XPATH(brj_escl_status_xml(&st), "//scan:AdfState", "ScannerAdfEmpty");
}

static int parse(const char *xml, brj_escl_settings_t *out, char *err, size_t errlen) {
  return brj_escl_parse_settings(brj_model_j470dw(), xml, strlen(xml), out, err, errlen);
}

#define ASSERT_AREA(rq, x_, y_, w_, h_) do { \
  ASSERT_EQ_INT((rq).area.x, x_); \
  ASSERT_EQ_INT((rq).area.y, y_); \
  ASSERT_EQ_INT((rq).area.w, w_); \
  ASSERT_EQ_INT((rq).area.h, h_); \
} while (0)

TEST(settings_airscan_glass) {
  const char *xml = SETTINGS_OPEN
    "<pwg:Version>2.63</pwg:Version><scan:Intent>Document</scan:Intent>"
    REGION("0", "0", "2480", "3484")
    "<pwg:InputSource>Platen</pwg:InputSource><scan:ColorMode>Grayscale8</scan:ColorMode>"
    "<scan:XResolution>300</scan:XResolution><scan:YResolution>300</scan:YResolution>"
    "<pwg:DocumentFormat>image/png</pwg:DocumentFormat>" SETTINGS_CLOSE;
  brj_escl_settings_t out;
  char err[128];
  ASSERT_EQ_INT(parse(xml, &out, err, sizeof err), 0);
  ASSERT_EQ_INT(out.rq.source, BRJ_SCAN_SRC_FLATBED);
  ASSERT_EQ_INT(out.rq.mode, BRJ_SCAN_GRAY);
  ASSERT_EQ_INT(out.rq.dpi, 300);
  ASSERT_EQ_INT(out.format, BRJ_ESCL_PNG);
  ASSERT_AREA(out.rq, 0, 0, 0, 0);
}

TEST(settings_other_prefixes) {
  const char *xml = "<a:ScanSettings xmlns:a='" SCAN_NS "' xmlns:b='" PWG_NS "'>"
    "<b:Version>2.63</b:Version><a:Intent>Document</a:Intent>"
    "<b:ScanRegions><b:ScanRegion>"
    "<b:ContentRegionUnits>escl:ThreeHundredthsOfInches</b:ContentRegionUnits>"
    "<b:XOffset>0</b:XOffset><b:YOffset>0</b:YOffset>"
    "<b:Width>2480</b:Width><b:Height>3484</b:Height></b:ScanRegion></b:ScanRegions>"
    "<b:InputSource>Platen</b:InputSource><a:ColorMode>Grayscale8</a:ColorMode>"
    "<a:XResolution>300</a:XResolution><a:YResolution>300</a:YResolution>"
    "<b:DocumentFormat>image/png</b:DocumentFormat></a:ScanSettings>";
  brj_escl_settings_t out;
  ASSERT_EQ_INT(parse(xml, &out, NULL, 0), 0);
  ASSERT_EQ_INT(out.rq.source, BRJ_SCAN_SRC_FLATBED);
  ASSERT_EQ_INT(out.rq.mode, BRJ_SCAN_GRAY);
  ASSERT_EQ_INT(out.rq.dpi, 300);
  ASSERT_EQ_INT(out.format, BRJ_ESCL_PNG);
  ASSERT_AREA(out.rq, 0, 0, 0, 0);
}

TEST(settings_defaults) {
  brj_escl_settings_t out;
  ASSERT_EQ_INT(parse("<scan:ScanSettings xmlns:scan='" SCAN_NS "'/>", &out, NULL, 0), 0);
  ASSERT_EQ_INT(out.rq.source, BRJ_SCAN_SRC_FLATBED);
  ASSERT_EQ_INT(out.rq.mode, BRJ_SCAN_COLOR);
  ASSERT_EQ_INT(out.rq.dpi, 300);
  ASSERT_EQ_INT(out.rq.brightness, 50);
  ASSERT_EQ_INT(out.rq.contrast, 50);
  ASSERT_EQ_INT(out.format, BRJ_ESCL_PNG);
  ASSERT_AREA(out.rq, 0, 0, 0, 0);
}

TEST(settings_partial_region) {
  brj_escl_settings_t out;
  ASSERT_EQ_INT(parse(SETTINGS_OPEN REGION("236", "236", "591", "591") SETTINGS_CLOSE,
                      &out, NULL, 0), 0);
  ASSERT_AREA(out.rq, 1998, 1998, 5004, 5004);
}

TEST(settings_feeder_region_ignored) {
  brj_escl_settings_t out;
  const char *xml = SETTINGS_OPEN REGION("9999", "0", "0", "3484")
    "<pwg:InputSource>Feeder</pwg:InputSource>" SETTINGS_CLOSE;
  ASSERT_EQ_INT(parse(xml, &out, NULL, 0), 0);
  ASSERT_EQ_INT(out.rq.source, BRJ_SCAN_SRC_ADF);
  ASSERT_AREA(out.rq, 0, 0, 0, 0);
}

TEST(settings_format_ext_takes_precedence) {
  brj_escl_settings_t out;
  const char *xml = SETTINGS_OPEN "<pwg:DocumentFormat>application/pdf</pwg:DocumentFormat>"
    "<scan:DocumentFormatExt>image/jpeg</scan:DocumentFormatExt>" SETTINGS_CLOSE;
  ASSERT_EQ_INT(parse(xml, &out, NULL, 0), 0);
  ASSERT_EQ_INT(out.format, BRJ_ESCL_JPEG);
  ASSERT_EQ_STR(brj_escl_format_mime(out.format), "image/jpeg");
  ASSERT_EQ_STR(brj_escl_format_mime(BRJ_ESCL_PNG), "image/png");
}

TEST(settings_409) {
  static const char *const bad[] = {
    SETTINGS_OPEN "<pwg:InputSource>Camera</pwg:InputSource>" SETTINGS_CLOSE,
    SETTINGS_OPEN "<scan:ColorMode>RGB48</scan:ColorMode>" SETTINGS_CLOSE,
    SETTINGS_OPEN "<scan:XResolution>300</scan:XResolution>"
      "<scan:YResolution>600</scan:YResolution>" SETTINGS_CLOSE,
    SETTINGS_OPEN "<scan:XResolution>1200</scan:XResolution>"
      "<scan:YResolution>1200</scan:YResolution>" SETTINGS_CLOSE,
    SETTINGS_OPEN "<pwg:DocumentFormat>application/pdf</pwg:DocumentFormat>" SETTINGS_CLOSE,
    SETTINGS_OPEN "<scan:ColorMode>BlackAndWhite1</scan:ColorMode>"
      "<pwg:DocumentFormat>image/jpeg</pwg:DocumentFormat>" SETTINGS_CLOSE,
    SETTINGS_OPEN "<scan:Duplex>true</scan:Duplex>" SETTINGS_CLOSE,
    SETTINGS_OPEN REGION("0", "0", "0", "3484") SETTINGS_CLOSE,
    SETTINGS_OPEN REGION("2500", "0", "20", "20") SETTINGS_CLOSE,
  };
  for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
    brj_escl_settings_t out;
    char err[128] = "";
    ASSERT_EQ_INT(parse(bad[i], &out, err, sizeof err), 409);
    ASSERT_TRUE(err[0] != '\0');
  }
}

TEST(settings_400) {
  brj_escl_settings_t out;
  ASSERT_EQ_INT(parse("<oops", &out, NULL, 0), 400);
  ASSERT_EQ_INT(parse("<ScanJob/>", &out, NULL, 0), 400);
}

TEST(settings_entity_expansion_refused) {
  brj_escl_settings_t out;
  const char *internal = "<!DOCTYPE ScanSettings [<!ENTITY mode 'RGB24'>]>"
    "<ScanSettings><ColorMode>&mode;</ColorMode></ScanSettings>";
  const char *external = "<!DOCTYPE ScanSettings SYSTEM 'urn:brj:test-dtd'><ScanSettings/>";
  struct timespec start, end;
  clock_gettime(CLOCK_MONOTONIC, &start);
  ASSERT_EQ_INT(parse(internal, &out, NULL, 0), 400);
  ASSERT_EQ_INT(parse(external, &out, NULL, 0), 400);
  clock_gettime(CLOCK_MONOTONIC, &end);
  ASSERT_TRUE((end.tv_sec - start.tv_sec) + (end.tv_nsec - start.tv_nsec) / 1e9 < 1);
}

static int external_loads;

static xmlParserInputPtr count_external_load(const char *url, const char *id,
                                             xmlParserCtxtPtr ctxt) {
  (void)url;
  (void)id;
  (void)ctxt;
  external_loads++;
  return NULL;
}

TEST(settings_external_entity_never_loaded) {
  static const char *const bad[] = {
    "<!DOCTYPE ScanSettings SYSTEM 'file:///etc/passwd'><ScanSettings/>",
    "<!DOCTYPE ScanSettings [<!ENTITY x SYSTEM 'file:///etc/passwd'>]>"
      "<ScanSettings><ColorMode>&x;</ColorMode></ScanSettings>",
    "<!DOCTYPE ScanSettings [<!ENTITY % p SYSTEM 'file:///etc/passwd'> %p;]>"
      "<ScanSettings/>",
  };
  enum { COUNT = sizeof bad / sizeof bad[0] };
  int status[COUNT];
  external_loads = 0;
  xmlExternalEntityLoader previous = xmlGetExternalEntityLoader();
  xmlSetExternalEntityLoader(count_external_load);
  for (size_t i = 0; i < COUNT; i++) {
    brj_escl_settings_t out;
    status[i] = parse(bad[i], &out, NULL, 0);
  }
  xmlSetExternalEntityLoader(previous);
  for (size_t i = 0; i < COUNT; i++)
    ASSERT_EQ_INT(status[i], 400);
  ASSERT_EQ_INT(external_loads, 0);
}

// --- the Windows profiles (scan.md §9) ---

static int parse_as(brj_scan_profile_t p, const char *xml, brj_escl_settings_t *out, char *err,
                    size_t errlen) {
  return brj_escl_parse_settings(brj_model_j470dw_scan(p), xml, strlen(xml), out, err, errlen);
}

#define FEEDER "<pwg:InputSource>Feeder</pwg:InputSource>"

TEST(windows_caps) {
  const brj_model_t *w = brj_model_j470dw_scan(BRJ_SCAN_PROFILE_WIA);
  const brj_model_t *t = brj_model_j470dw_scan(BRJ_SCAN_PROFILE_TWAIN);
  ASSERT_XPATH(brj_escl_caps_xml(w, uuid, ""), "//scan:Platen//scan:MaxWidth", "2550");
  ASSERT_XPATH(brj_escl_caps_xml(w, uuid, ""), "//scan:Platen//scan:MaxHeight", "3507");
  ASSERT_XPATH(brj_escl_caps_xml(w, uuid, ""), "//scan:Adf//scan:MaxHeight", "4200");
  ASSERT_XPATH(brj_escl_caps_xml(w, uuid, ""), "//scan:BrightnessSupport/scan:Max", "100");
  ASSERT_XPATH(brj_escl_caps_xml(w, uuid, ""), "//scan:ContrastSupport/scan:Normal", "50");
  ASSERT_XPATH(brj_escl_caps_xml(t, uuid, ""), "//scan:Platen//scan:MaxWidth", "2480");
  ASSERT_XPATH(caps(), "count(//scan:BrightnessSupport)", "0");
}

TEST(windows_brightness_and_contrast) {
  brj_escl_settings_t out;
  char err[128];
  const char *xml = SETTINGS_OPEN "<scan:Brightness>30</scan:Brightness>"
    "<scan:Contrast>70</scan:Contrast>" SETTINGS_CLOSE;
  ASSERT_EQ_INT(parse_as(BRJ_SCAN_PROFILE_WIA, xml, &out, err, sizeof err), 0);
  ASSERT_EQ_INT(out.rq.brightness, 30);
  ASSERT_EQ_INT(out.rq.contrast, 70);
  ASSERT_EQ_INT(parse(xml, &out, err, sizeof err), 0); // compat ignores them, as before
  ASSERT_EQ_INT(out.rq.brightness, 50);
  ASSERT_EQ_INT(parse_as(BRJ_SCAN_PROFILE_WIA,
                         SETTINGS_OPEN "<scan:Contrast>101</scan:Contrast>" SETTINGS_CLOSE,
                         &out, err, sizeof err), 409);
}

TEST(windows_regions) {
  brj_escl_settings_t out;
  char err[128];
  const char *part = SETTINGS_OPEN REGION("100", "4000", "600", "150") FEEDER SETTINGS_CLOSE;
  ASSERT_EQ_INT(parse_as(BRJ_SCAN_PROFILE_WIA, part, &out, err, sizeof err), 0);
  ASSERT_AREA(out.rq, 847, 33867, 5080, 1270);
  const char *whole = SETTINGS_OPEN REGION("0", "0", "2550", "4200") FEEDER SETTINGS_CLOSE;
  ASSERT_EQ_INT(parse_as(BRJ_SCAN_PROFILE_WIA, whole, &out, err, sizeof err), 0);
  ASSERT_AREA(out.rq, 0, 0, 0, 0);
  ASSERT_EQ_INT(parse_as(BRJ_SCAN_PROFILE_TWAIN, part, &out, err, sizeof err), 409);
  ASSERT_TRUE(err[0]);
}

RUN_TESTS()
