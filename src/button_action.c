#include "button_action.h"

static bool no_output(void *ctx, const brj_scan_page_t *page) {
  (void)ctx;
  (void)page;
  return false;
}

// Temporary action for the registrar/listener tests. The real scan runner
// requires a page callback, so abort delivery until the file writer is wired.
brj_scan_result_t brj_button_run(const brj_buttons_cfg_t *c, const brj_buttons_conf_t *conf,
    brj_skey_func_t f, const char *host, bool (*canceled)(void *), void *cancel_ctx,
    const struct tm *when, int *pages, char *err, size_t errlen) {
  (void)when;
  *pages = 0;
  brj_scan_opts_t opts;
  brj_scan_opts_default(&opts);
  opts.port = c->scan_port;
  opts.canceled = canceled;
  opts.cancel_ctx = cancel_ctx;
  brj_scan_request_t request;
  brj_scan_request_default(&request);
  request.source = conf->action[f].source;
  request.mode = conf->action[f].mode;
  request.dpi = conf->action[f].dpi;
  return c->run(c->model, host, &opts, &request,
                c->run == brj_scan_run ? no_output : NULL, NULL, err, errlen);
}
