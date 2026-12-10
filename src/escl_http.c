// SPDX-License-Identifier: GPL-3.0-or-later
#define _GNU_SOURCE
#include "escl_http.h"

#include "escl.h"

#include <cups/http.h>
#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAX_CONNECTIONS 8
#define MAX_BODY (64 * 1024)
#define IO_TIMEOUT 10.0
#define SCAN_JOBS "/eSCL/ScanJobs"
#define JOB_PREFIX SCAN_JOBS "/"

typedef struct {
  brj_escl_http_t *server;
  http_t *http;
} connection_t;

struct brj_escl_http_s {
  brj_escl_t *core;
  char hostname[HTTP_MAX_HOST];
  char *caps_xml;
  void (*log)(void *, int, const char *);
  void *log_ctx;
  int listeners[2], stop_pipe[2];
  pthread_t accept_thread;
  pthread_attr_t detached;
  pthread_mutex_t mutex, document;
  pthread_cond_t drained;
  connection_t slots[MAX_CONNECTIONS];
  unsigned active;
};

static bool valid_port(const char *port) {
  unsigned n = 0;
  if (!*port)
    return false;
  for (; *port; port++) {
    if (*port < '0' || *port > '9')
      return false;
    n = 10 * n + (unsigned)(*port - '0');
    if (n > 65535)
      return false;
  }
  return n > 0;
}

bool brj_escl_host_ok(const char *host, const char *hostname) {
  if (!host || !*host || strlen(host) >= HTTP_MAX_HOST)
    return false;

  if (*host == '[') {
    return !strncmp(host, "[::1]", 5) &&
      (!host[5] || (host[5] == ':' && valid_port(host + 6)));
  }

  const char *port = strchr(host, ':');
  if (port && !valid_port(port + 1))
    return false;
  size_t len = port ? (size_t)(port - host) : strlen(host);
  if ((len == 9 && !strncasecmp(host, "localhost", len)) ||
      (len == 9 && !strncmp(host, "127.0.0.1", len)))
    return true;
  if (!hostname || !*hostname)
    return false;

  if (len && host[len - 1] == '.')
    len--;
  size_t name_len = strlen(hostname);
  if (name_len > len || strncasecmp(host, hostname, name_len))
    return false;
  return len == name_len ||
    (len == name_len + 6 && !strncasecmp(host + name_len, ".local", 6));
}

static bool client_gone(void *ctx) {
  http_t *http = ctx;
  struct pollfd fd = { .fd = httpGetFd(http), .events = POLLRDHUP };
  return poll(&fd, 1, 0) > 0 &&
    (fd.revents & (POLLRDHUP | POLLHUP | POLLERR | POLLNVAL));
}

static bool respond(connection_t *c, http_status_t status, const char *mime, size_t len,
                    const char *allow, const char *location) {
  http_t *http = c->http;
  if (status >= 400 && c->server->log) {
    char message[128];
    snprintf(message, sizeof(message), "eSCL HTTP %d %s", status, httpStatus(status));
    c->server->log(c->server->log_ctx, 1, message);
  }
  httpClearFields(http);
  httpSetCookie(http, NULL);
  if (mime)
    httpSetField(http, HTTP_FIELD_CONTENT_TYPE, mime);
  if (allow)
    httpSetField(http, HTTP_FIELD_ALLOW, allow);
  if (location)
    httpSetField(http, HTTP_FIELD_LOCATION, location);
  if (len)
    httpSetLength(http, len);
  else
    httpSetField(http, HTTP_FIELD_CONTENT_LENGTH, "0");
  return httpWriteResponse(http, status) == 0;
}

static bool send_text(connection_t *c, http_status_t status, const char *mime, const char *text) {
  size_t len = text ? strlen(text) : 0;
  return respond(c, status, mime, len, NULL, NULL) &&
    (!len || (httpWrite2(c->http, text, len) == (ssize_t)len && httpFlushWrite(c->http) >= 0));
}

static bool post_job(connection_t *c, const char *host) {
  http_t *http = c->http;
  const char *encoding = httpGetField(http, HTTP_FIELD_TRANSFER_ENCODING);
  const char *length_field = httpGetField(http, HTTP_FIELD_CONTENT_LENGTH);
  bool chunked = *encoding && !strcasecmp(encoding, "chunked");
  if (*encoding && (!chunked || *length_field))
    return send_text(c, HTTP_STATUS_BAD_REQUEST, NULL, NULL);

  off_t length = *length_field ? httpGetLength2(http) : 0;
  if (length < 0)
    return send_text(c, HTTP_STATUS_BAD_REQUEST, NULL, NULL);
  if (length > MAX_BODY)
    return send_text(c, HTTP_STATUS_REQUEST_TOO_LARGE, NULL, NULL);
  if (httpGetExpect(http) == HTTP_STATUS_CONTINUE &&
      httpWriteResponse(http, HTTP_STATUS_CONTINUE) < 0)
    return false;

  char body[MAX_BODY + 1];
  size_t used = 0;
  while (httpGetState(http) == HTTP_STATE_POST_RECV && (chunked || used < (size_t)length)) {
    ssize_t n = httpRead2(http, body + used, sizeof(body) - used);
    if (n < 0)
      return false;
    if (!n)
      break;
    used += (size_t)n;
    if (used > MAX_BODY)
      return send_text(c, HTTP_STATUS_REQUEST_TOO_LARGE, NULL, NULL);
  }
  if ((!chunked && used != (size_t)length) ||
      (chunked && httpGetState(http) != HTTP_STATE_POST_SEND))
    return send_text(c, HTTP_STATUS_BAD_REQUEST, NULL, NULL);

  char uuid[37], error[256] = "";
  int status = brj_escl_start_job(c->server->core, body, used, client_gone, http,
                                uuid, error, sizeof(error));
  if (status != HTTP_STATUS_CREATED)
    return !client_gone(http) && send_text(c, status, "text/plain", error);

  char location[HTTP_MAX_HOST + sizeof("http://" JOB_PREFIX) + sizeof(uuid)];
  snprintf(location, sizeof(location), "http://%s" JOB_PREFIX "%s", host, uuid);
  if (!client_gone(http) && respond(c, status, NULL, 0, NULL, location))
    return true;
  brj_escl_delete_job(c->server->core, uuid);
  return false;
}

static bool send_document(connection_t *c, const char *uuid, const char *path, const char *mime) {
  FILE *fp = fopen(path, "rb");
  if (!fp)
    return send_text(c, errno == ENOENT ? HTTP_STATUS_NOT_FOUND : HTTP_STATUS_SERVER_ERROR,
                     NULL, NULL);

  struct stat st;
  bool sent = false;
  if (fstat(fileno(fp), &st) || st.st_size <= 0) {
    sent = send_text(c, HTTP_STATUS_SERVER_ERROR, NULL, NULL);
  } else if (respond(c, HTTP_STATUS_OK, mime, (size_t)st.st_size, NULL, NULL)) {
    char buffer[16384];
    off_t remaining = st.st_size;
    while (remaining > 0) {
      size_t n = fread(buffer, 1, sizeof(buffer), fp);
      if (!n || httpWrite2(c->http, buffer, n) != (ssize_t)n)
        break;
      remaining -= (off_t)n;
    }
    sent = remaining == 0 && httpFlushWrite(c->http) >= 0;
    if (sent)
      brj_escl_document_sent(c->server->core, uuid, path);
  }
  fclose(fp);
  return sent;
}

static bool next_document(connection_t *c, const char *uuid) {
  brj_escl_t *core = c->server->core;
  char path[PATH_MAX];
  const char *mime;
  int status = brj_escl_next_document(core, uuid, client_gone, c->http,
                                     path, sizeof(path), &mime);
  bool sent = false;
  if (status == HTTP_STATUS_OK) {
    // A concurrent transfer may have acknowledged the page while we waited.
    pthread_mutex_lock(&c->server->document);
    status = brj_escl_next_document(core, uuid, client_gone, c->http,
                                    path, sizeof(path), &mime);
    if (status == HTTP_STATUS_OK)
      sent = send_document(c, uuid, path, mime);
    pthread_mutex_unlock(&c->server->document);
  }
  return status == HTTP_STATUS_OK ? sent :
    !client_gone(c->http) && send_text(c, status, NULL, NULL);
}

static bool route(connection_t *c, http_state_t method, const char *path, const char *host) {
  http_state_t expected;
  char uuid[37];
  bool caps = !strcmp(path, "/eSCL/ScannerCapabilities");
  if (caps || !strcmp(path, "/eSCL/ScannerStatus")) {
    expected = HTTP_STATE_GET;
  } else if (!strcmp(path, SCAN_JOBS)) {
    expected = HTTP_STATE_POST;
  } else if (!strncmp(path, JOB_PREFIX, sizeof(JOB_PREFIX) - 1)) {
    const char *id = path + sizeof(JOB_PREFIX) - 1;
    size_t len = strspn(id, "0123456789abcdefABCDEF-");
    if (len != sizeof(uuid) - 1 || (id[len] && strcmp(id + len, "/NextDocument")))
      return send_text(c, HTTP_STATUS_NOT_FOUND, NULL, NULL);
    memcpy(uuid, id, len);
    uuid[len] = '\0';
    expected = id[len] ? HTTP_STATE_GET : HTTP_STATE_DELETE;
  } else {
    return send_text(c, HTTP_STATUS_NOT_FOUND, NULL, NULL);
  }

  if (method != expected) {
    const char *allow = expected == HTTP_STATE_GET ? "GET" :
                        expected == HTTP_STATE_POST ? "POST" : "DELETE";
    return respond(c, HTTP_STATUS_METHOD_NOT_ALLOWED, NULL, 0, allow, NULL);
  }

  if (method == HTTP_STATE_POST)
    return post_job(c, host);
  if (method == HTTP_STATE_DELETE)
    return send_text(c, brj_escl_delete_job(c->server->core, uuid), NULL, NULL);
  if (caps)
    return send_text(c, HTTP_STATUS_OK, "text/xml", c->server->caps_xml);
  if (!strcmp(path, "/eSCL/ScannerStatus")) {
    char *xml = brj_escl_status(c->server->core);
    bool sent = send_text(c, xml ? HTTP_STATUS_OK : HTTP_STATUS_SERVER_ERROR, "text/xml", xml);
    free(xml);
    return sent;
  }

  return next_document(c, uuid);
}

static void *serve_connection(void *ctx) {
  connection_t *c = ctx;
  brj_escl_http_t *h = c->server;
  http_t *http = c->http;
  httpSetTimeout(http, IO_TIMEOUT, NULL, NULL);
  for (;;) {
    char path[4096];
    http_state_t method = httpReadRequest(http, path, sizeof(path));
    if (method == HTTP_STATE_WAITING)
      continue;
    if (method == HTTP_STATE_ERROR)
      break;
    if (h->log) {
      char message[256];
      snprintf(message, sizeof(message), "eSCL HTTP %s %.200s", httpStateString(method), path);
      h->log(h->log_ctx, 0, message);
    }
    if (method == HTTP_STATE_UNKNOWN_METHOD || method == HTTP_STATE_UNKNOWN_VERSION) {
      send_text(c, method == HTTP_STATE_UNKNOWN_METHOD ? HTTP_STATUS_NOT_IMPLEMENTED :
                HTTP_STATUS_NOT_SUPPORTED, NULL, NULL);
      break;
    }
    http_status_t headers = httpUpdate(http);
    const char *host = httpGetField(http, HTTP_FIELD_HOST);
    if (headers != HTTP_STATUS_OK || !brj_escl_host_ok(host, h->hostname)) {
      send_text(c, HTTP_STATUS_BAD_REQUEST, NULL, NULL);
      break;
    }
    char authority[HTTP_MAX_HOST];
    snprintf(authority, sizeof(authority), "%s", host);
    const char *length = httpGetField(http, HTTP_FIELD_CONTENT_LENGTH);
    if (!strcasecmp(httpGetField(http, HTTP_FIELD_CONNECTION), "close") ||
        (method != HTTP_STATE_POST &&
         (*httpGetField(http, HTTP_FIELD_TRANSFER_ENCODING) ||
          (*length && httpGetLength2(http) != 0))))
      httpSetKeepAlive(http, HTTP_KEEPALIVE_OFF);

    if (!route(c, method, path, authority) || httpGetKeepAlive(http) != HTTP_KEEPALIVE_ON)
      break;
  }

  pthread_mutex_lock(&h->mutex);
  httpClose(http);
  c->http = NULL;
  if (!--h->active)
    pthread_cond_signal(&h->drained);
  pthread_mutex_unlock(&h->mutex);
  return NULL;
}

static void accept_connection(brj_escl_http_t *h, int listener) {
  http_t *http = httpAcceptConnection(listener, 1);
  if (!http)
    return;
  pthread_mutex_lock(&h->mutex);
  for (size_t i = 0; i < MAX_CONNECTIONS; i++) {
    connection_t *c = &h->slots[i];
    if (c->http)
      continue;
    *c = (connection_t){ h, http };
    pthread_t thread;
    if (!pthread_create(&thread, &h->detached, serve_connection, c)) {
      h->active++;
      pthread_mutex_unlock(&h->mutex);
      return;
    }
    c->http = NULL;
    break;
  }
  pthread_mutex_unlock(&h->mutex);

  connection_t rejected = { h, http };
  httpSetTimeout(http, 0.1, NULL, NULL);
  httpSetKeepAlive(http, HTTP_KEEPALIVE_OFF);
  respond(&rejected, HTTP_STATUS_SERVICE_UNAVAILABLE, NULL, 0, NULL, NULL);
  httpClose(http);
}

static void *accept_worker(void *ctx) {
  brj_escl_http_t *h = ctx;
  sigset_t signals;
  sigemptyset(&signals);
  sigaddset(&signals, SIGPIPE);
  pthread_sigmask(SIG_BLOCK, &signals, NULL);
  struct pollfd fds[] = {
    { .fd = h->stop_pipe[0], .events = POLLIN },
    { .fd = h->listeners[0], .events = POLLIN },
    { .fd = h->listeners[1], .events = POLLIN }
  };
  for (;;) {
    int ready = poll(fds, sizeof(fds) / sizeof(*fds), -1);
    if (ready < 0 && errno == EINTR)
      continue;
    if (ready < 0 || fds[0].revents)
      return NULL;
    for (size_t i = 1; i < sizeof(fds) / sizeof(*fds); i++) {
      if (fds[i].revents & POLLIN)
        accept_connection(h, fds[i].fd);
    }
  }
}

static bool family_unavailable(int error) {
  return error == EAFNOSUPPORT || error == EPROTONOSUPPORT || error == EADDRNOTAVAIL;
}

brj_escl_http_t *brj_escl_http_start(brj_escl_t *core, int port, const char *hostname,
    const char *caps_xml, void (*log)(void *, int, const char *), void *log_ctx) {
  brj_escl_http_t *h = calloc(1, sizeof(*h));
  if (!h)
    return NULL;

  h->core = core;
  h->log = log;
  h->log_ctx = log_ctx;
  snprintf(h->hostname, sizeof(h->hostname), "%s", hostname);
  h->caps_xml = strdup(caps_xml);
  http_addr_t v4 = { .ipv4 = { .sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK) } };
  http_addr_t v6 = { .ipv6 = { .sin6_family = AF_INET6, .sin6_addr = IN6ADDR_LOOPBACK_INIT } };
  h->listeners[0] = httpAddrListen(&v4, port);
  bool v4_failed = h->listeners[0] < 0 && !family_unavailable(errno);
  h->listeners[1] = httpAddrListen(&v6, port);
  bool v6_failed = h->listeners[1] < 0 && !family_unavailable(errno);
  if (!h->caps_xml || v4_failed || v6_failed ||
      (h->listeners[0] < 0 && h->listeners[1] < 0) || pipe(h->stop_pipe))
    goto fail_listeners;
  if (pthread_mutex_init(&h->mutex, NULL))
    goto fail_pipe;
  if (pthread_mutex_init(&h->document, NULL))
    goto fail_mutex;
  if (pthread_cond_init(&h->drained, NULL))
    goto fail_document;
  if (pthread_attr_init(&h->detached))
    goto fail_cond;
  if (pthread_attr_setdetachstate(&h->detached, PTHREAD_CREATE_DETACHED) ||
      pthread_create(&h->accept_thread, NULL, accept_worker, h))
    goto fail_attr;
  return h;

fail_attr:
  pthread_attr_destroy(&h->detached);
fail_cond:
  pthread_cond_destroy(&h->drained);
fail_document:
  pthread_mutex_destroy(&h->document);
fail_mutex:
  pthread_mutex_destroy(&h->mutex);
fail_pipe:
  close(h->stop_pipe[0]);
  close(h->stop_pipe[1]);
fail_listeners:
  for (size_t i = 0; i < 2; i++)
    if (h->listeners[i] >= 0)
      close(h->listeners[i]);
  free(h->caps_xml);
  free(h);
  return NULL;
}

void brj_escl_http_stop(brj_escl_http_t *h) {
  if (!h)
    return;

  close(h->stop_pipe[1]);
  pthread_join(h->accept_thread, NULL);
  close(h->stop_pipe[0]);
  for (size_t i = 0; i < 2; i++)
    if (h->listeners[i] >= 0)
      close(h->listeners[i]);

  pthread_mutex_lock(&h->mutex);
  for (size_t i = 0; i < MAX_CONNECTIONS; i++)
    if (h->slots[i].http)
      shutdown(httpGetFd(h->slots[i].http), SHUT_RDWR);
  while (h->active)
    pthread_cond_wait(&h->drained, &h->mutex);
  pthread_mutex_unlock(&h->mutex);

  pthread_attr_destroy(&h->detached);
  pthread_cond_destroy(&h->drained);
  pthread_mutex_destroy(&h->document);
  pthread_mutex_destroy(&h->mutex);
  free(h->caps_xml);
  free(h);
}
