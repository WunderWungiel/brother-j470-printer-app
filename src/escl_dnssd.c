// SPDX-License-Identifier: GPL-3.0-or-later
#define _POSIX_C_SOURCE 200809L
#include "escl_dnssd.h"

#include <avahi-client/client.h>
#include <avahi-client/publish.h>
#include <avahi-common/alternative.h>
#include <avahi-common/error.h>
#include <avahi-common/malloc.h>
#include <avahi-common/thread-watch.h>
#include <avahi-common/timeval.h>
#include <net/if.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

struct brj_escl_dnssd_s {
  AvahiThreadedPoll *thread;
  const AvahiPoll *poll;
  AvahiTimeout *retry;
  AvahiClient *client;
  AvahiEntryGroup *group;
  void (*log)(void *, int, const char *);
  void *log_ctx;
  char *name;
  char uuid[256], icon[256], admin[64];
  AvahiIfIndex interface;
  int port;
  bool running, failed, unavailable;
};

static void release_client(brj_escl_dnssd_t *d) {
  if (d->client) {
    // Avahi owns and frees the client's entry group as well.
    avahi_client_free(d->client);
    d->client = NULL;
    d->group = NULL;
  }
}

static void report_unavailable(brj_escl_dnssd_t *d, const char *reason) {
  if (d->unavailable)
    return;
  d->unavailable = true;
  if (d->log) {
    char message[256];
    snprintf(message, sizeof(message), "eSCL DNS-SD unavailable: %s.", reason);
    d->log(d->log_ctx, 2, message);
  }
}

static void report_failure(brj_escl_dnssd_t *d, const char *reason) {
  if (d->failed)
    return;
  d->failed = true;
  report_unavailable(d, reason);
  // Avahi can still be dispatching a client or group event. Retire that
  // client from the timer, with the same backoff for every failed attempt.
  struct timeval next;
  d->poll->timeout_update(d->retry, avahi_elapse_time(&next, 5000, 0));
}

static bool rename_service(brj_escl_dnssd_t *d) {
  char *next = avahi_alternative_service_name(d->name);
  if (!next) {
    report_failure(d, "cannot allocate an alternative service name");
    return false;
  }
  avahi_free(d->name);
  d->name = next;
  if (d->log) {
    char message[256];
    snprintf(message, sizeof(message), "eSCL DNS-SD name collision, trying '%s'.", next);
    d->log(d->log_ctx, 2, message);
  }
  return true;
}

static void publish(brj_escl_dnssd_t *d, AvahiEntryGroup *group) {
  int rc;
  do {
    rc = avahi_entry_group_add_service(
      group, d->interface, AVAHI_PROTO_UNSPEC, AVAHI_PUBLISH_NO_COOKIE,
      d->name, "_uscan._tcp", NULL, NULL, (uint16_t)d->port,
      "txtvers=1", "vers=2.63", "rs=eSCL", "ty=Brother MFC-J470DW", d->uuid,
      "pdl=image/png,image/jpeg", "cs=color,grayscale,binary", "is=platen,adf",
      "duplex=F", d->icon, d->admin, NULL);
  } while (rc == AVAHI_ERR_COLLISION && rename_service(d));
  if (rc >= 0)
    rc = avahi_entry_group_commit(group);
  if (rc < 0)
    report_failure(d, avahi_strerror(rc));
}

static void group_event(AvahiEntryGroup *group, AvahiEntryGroupState state, void *ctx) {
  brj_escl_dnssd_t *d = ctx;
  if (d->failed)
    return;
  if (state == AVAHI_ENTRY_GROUP_COLLISION && rename_service(d)) {
    int rc = avahi_entry_group_reset(group);
    if (rc < 0)
      report_failure(d, avahi_strerror(rc));
    else
      publish(d, group);
  } else if (state == AVAHI_ENTRY_GROUP_FAILURE) {
    report_failure(d, avahi_strerror(avahi_client_errno(avahi_entry_group_get_client(group))));
  } else if (state == AVAHI_ENTRY_GROUP_ESTABLISHED && d->unavailable) {
    d->unavailable = false;
    if (d->log)
      d->log(d->log_ctx, 1, "eSCL DNS-SD advertisement established.");
  }
}

static void client_event(AvahiClient *client, AvahiClientState state, void *ctx) {
  brj_escl_dnssd_t *d = ctx;
  if (d->failed)
    return;
  if (state == AVAHI_CLIENT_FAILURE) {
    report_failure(d, avahi_strerror(avahi_client_errno(client)));
  } else if (state == AVAHI_CLIENT_CONNECTING) {
    report_unavailable(d, "waiting for Avahi");
  } else if (state == AVAHI_CLIENT_S_RUNNING) {
    if (!d->group)
      d->group = avahi_entry_group_new(client, group_event, d);
    if (!d->group)
      report_failure(d, avahi_strerror(avahi_client_errno(client)));
    else if (!d->failed && avahi_entry_group_is_empty(d->group))
      publish(d, d->group);
  } else if (d->group &&
             (state == AVAHI_CLIENT_S_COLLISION || state == AVAHI_CLIENT_S_REGISTERING)) {
    int rc = avahi_entry_group_reset(d->group);
    if (rc < 0)
      report_failure(d, avahi_strerror(rc));
  }
}

static void retry_timeout(AvahiTimeout *timeout, void *ctx) {
  (void)timeout;
  brj_escl_dnssd_t *d = ctx;
  release_client(d);
  d->failed = false;
  int error;
  // client_event may run here before avahi_client_new returns.
  d->client = avahi_client_new(d->poll, AVAHI_CLIENT_NO_FAIL, client_event, d, &error);
  if (!d->client)
    report_failure(d, avahi_strerror(error));
}

brj_escl_dnssd_t *brj_escl_dnssd_start(const char *name, int port, const char *uuid,
    int admin_port, const char *icon_path, void (*log)(void *, int, const char *),
    void *log_ctx) {
  brj_escl_dnssd_t *d = calloc(1, sizeof(*d));
  if (!d) {
    if (log)
      log(log_ctx, 2, "eSCL DNS-SD unavailable: out of memory.");
    return NULL;
  }

  d->log = log;
  d->log_ctx = log_ctx;
  d->port = port;
  d->interface = (AvahiIfIndex)if_nametoindex("lo");
  if (!d->interface) {
    report_unavailable(d, "loopback interface is unavailable");
    goto fail;
  }
  d->name = avahi_strdup(name);
  d->thread = avahi_threaded_poll_new();
  if (!d->name || !d->thread) {
    report_unavailable(d, "out of memory");
    goto fail;
  }
  if (snprintf(d->uuid, sizeof(d->uuid), "uuid=%s", uuid) >= (int)sizeof(d->uuid) ||
      snprintf(d->icon, sizeof(d->icon), "representation=http://localhost:%d%s",
               admin_port, icon_path) >= (int)sizeof(d->icon)) {
    report_unavailable(d, "TXT record exceeds 255 bytes");
    goto fail;
  }
  snprintf(d->admin, sizeof(d->admin), "adminurl=http://localhost:%d/", admin_port);

  // Allocate the sole retry timer before any client callback can run.
  // Its first dispatch creates the client without delaying the HTTP service.
  const struct timeval now = { 0 };
  d->poll = avahi_threaded_poll_get(d->thread);
  d->retry = d->poll->timeout_new(d->poll, &now, retry_timeout, d);
  if (!d->retry) {
    report_unavailable(d, "cannot create the Avahi retry timer");
    goto fail;
  }
  if (avahi_threaded_poll_start(d->thread) < 0) {
    report_unavailable(d, "cannot start the Avahi poll thread");
    goto fail;
  }
  d->running = true;
  return d;

fail:
  brj_escl_dnssd_stop(d);
  return NULL;
}

void brj_escl_dnssd_stop(brj_escl_dnssd_t *d) {
  if (!d)
    return;
  if (d->running)
    avahi_threaded_poll_stop(d->thread);
  if (d->retry)
    d->poll->timeout_free(d->retry);
  release_client(d);
  if (d->thread)
    avahi_threaded_poll_free(d->thread);
  avahi_free(d->name);
  free(d);
}
