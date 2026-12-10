// SPDX-License-Identifier: GPL-3.0-or-later
#include "escl_dnssd.h"
#include "test.h"

// Keep the shim's callback and ownership checks enabled in release builds.
#undef NDEBUG
#include <assert.h>
#include <avahi-client/client.h>
#include <avahi-client/publish.h>
#include <avahi-common/error.h>
#include <avahi-common/thread-watch.h>
#include <avahi-common/timeval.h>
#include <net/if.h>
#include <stdbool.h>

// Replace Avahi's event sources in this executable. Constructors deliver
// their first event synchronously, and timers run only when the clock advances.
struct AvahiThreadedPoll {
  bool running;
};

struct AvahiTimeout {
  AvahiTimeoutCallback callback;
  void *ctx;
  struct timeval deadline;
  bool allocated, armed;
};

struct AvahiClient {
  AvahiClientCallback callback;
  void *ctx;
};

struct AvahiEntryGroup {
  AvahiEntryGroupCallback callback;
  void *ctx;
  bool empty;
};

static struct {
  AvahiThreadedPoll thread;
  AvahiTimeout timer;
  AvahiClient client;
  AvahiEntryGroup group;
  AvahiClientFlags flags;
  AvahiClientState initial_state;
  AvahiUsec now;
  bool no_bus, live_client, live_group, dispatching, timer_dispatch;
  int attempts, clients_freed, groups_freed, commits, warnings;
  char name[256];
} mock;

static void client_event(AvahiClientState state) {
  assert(mock.live_client && !mock.dispatching);
  mock.dispatching = true;
  mock.client.callback(&mock.client, state, mock.client.ctx);
  mock.dispatching = false;
}

static void group_event(AvahiEntryGroupState state) {
  assert(mock.live_group);
  bool already_dispatching = mock.dispatching;
  mock.dispatching = true;
  mock.group.callback(&mock.group, state, mock.group.ctx);
  mock.dispatching = already_dispatching;
}

static void advance(int ms) {
  mock.now += (AvahiUsec)ms * 1000;
  AvahiTimeout *timer = &mock.timer;
  struct timeval now = { .tv_sec = mock.now / 1000000, .tv_usec = mock.now % 1000000 };
  if (timer->armed && avahi_timeval_compare(&now, &timer->deadline) >= 0) {
    assert(mock.thread.running && !mock.dispatching);
    timer->armed = false;
    mock.timer_dispatch = true;
    timer->callback(timer, timer->ctx);
    mock.timer_dispatch = false;
  }
}

struct timeval *avahi_elapse_time(struct timeval *tv, unsigned ms, unsigned jitter) {
  assert(jitter == 0);
  *tv = (struct timeval){ .tv_sec = mock.now / 1000000, .tv_usec = mock.now % 1000000 };
  return avahi_timeval_add(tv, (AvahiUsec)ms * 1000);
}

static void timeout_update(AvahiTimeout *timer, const struct timeval *deadline) {
  assert(timer == &mock.timer && timer->allocated);
  timer->armed = deadline != NULL;
  if (deadline)
    timer->deadline = *deadline;
}

static AvahiTimeout *timeout_new(const AvahiPoll *poll, const struct timeval *deadline,
                                AvahiTimeoutCallback callback, void *ctx) {
  (void)poll;
  assert(!mock.timer.allocated);
  mock.timer = (AvahiTimeout){ .allocated = true, .callback = callback, .ctx = ctx };
  timeout_update(&mock.timer, deadline);
  return &mock.timer;
}

static void timeout_free(AvahiTimeout *timer) {
  assert((!mock.thread.running || mock.timer_dispatch) && !mock.dispatching);
  timeout_update(timer, NULL);
  timer->allocated = false;
}

static const AvahiPoll poll_api = {
  .timeout_new = timeout_new, .timeout_update = timeout_update, .timeout_free = timeout_free,
};

AvahiThreadedPoll *avahi_threaded_poll_new(void) {
  return &mock.thread;
}

const AvahiPoll *avahi_threaded_poll_get(AvahiThreadedPoll *thread) {
  assert(thread == &mock.thread);
  return &poll_api;
}

int avahi_threaded_poll_start(AvahiThreadedPoll *thread) {
  assert(thread == &mock.thread && !thread->running);
  thread->running = true;
  return 0;
}

int avahi_threaded_poll_stop(AvahiThreadedPoll *thread) {
  assert(thread == &mock.thread && thread->running);
  thread->running = false;
  return 0;
}

void avahi_threaded_poll_free(AvahiThreadedPoll *thread) {
  assert(thread == &mock.thread && !thread->running);
  assert(!mock.timer.allocated && !mock.live_client && !mock.live_group);
}

AvahiClient *avahi_client_new(const AvahiPoll *poll, AvahiClientFlags flags,
                             AvahiClientCallback callback, void *ctx, int *error) {
  assert(poll == &poll_api && !mock.live_client);
  assert(mock.attempts == 0 || mock.timer_dispatch);
  mock.flags = flags;
  mock.attempts++;
  if (mock.no_bus) {
    *error = AVAHI_ERR_DBUS_ERROR;
    return NULL;
  }
  mock.live_client = true;
  mock.client = (AvahiClient){ .callback = callback, .ctx = ctx };
  client_event(mock.initial_state);
  return &mock.client;
}

int avahi_client_errno(AvahiClient *client) {
  assert(client == &mock.client && mock.live_client);
  return AVAHI_ERR_DISCONNECTED;
}

void avahi_client_free(AvahiClient *client) {
  assert(client == &mock.client && mock.live_client && !mock.dispatching);
  assert(!mock.thread.running || mock.timer_dispatch);
  if (mock.live_group) {
    mock.live_group = false;
    mock.groups_freed++;
  }
  mock.live_client = false;
  mock.clients_freed++;
}

AvahiEntryGroup *avahi_entry_group_new(AvahiClient *client,
                                      AvahiEntryGroupCallback callback, void *ctx) {
  assert(client == &mock.client && mock.live_client && !mock.live_group);
  mock.live_group = true;
  mock.group = (AvahiEntryGroup){ .callback = callback, .ctx = ctx, .empty = true };
  group_event(AVAHI_ENTRY_GROUP_UNCOMMITED);
  return &mock.group;
}

AvahiClient *avahi_entry_group_get_client(AvahiEntryGroup *group) {
  assert(group == &mock.group && mock.live_group);
  return &mock.client;
}

int avahi_entry_group_is_empty(AvahiEntryGroup *group) {
  assert(group == &mock.group && mock.live_group);
  return group->empty;
}

int avahi_entry_group_reset(AvahiEntryGroup *group) {
  assert(group == &mock.group && mock.live_group);
  group->empty = true;
  return 0;
}

int avahi_entry_group_add_service(AvahiEntryGroup *group, AvahiIfIndex interface,
                                 AvahiProtocol protocol, AvahiPublishFlags flags,
                                 const char *name, const char *type, const char *domain,
                                 const char *host, uint16_t port, ...) {
  assert(group == &mock.group && mock.live_group && group->empty);
  assert(interface > 0 && (unsigned)interface == if_nametoindex("lo"));
  assert(protocol == AVAHI_PROTO_UNSPEC && flags == AVAHI_PUBLISH_NO_COOKIE);
  assert(strcmp(type, "_uscan._tcp") == 0 && !domain && !host && port == 8632);
  snprintf(mock.name, sizeof(mock.name), "%s", name);
  group->empty = false;
  return 0;
}

int avahi_entry_group_commit(AvahiEntryGroup *group) {
  assert(group == &mock.group && mock.live_group && !group->empty);
  mock.commits++;
  group_event(AVAHI_ENTRY_GROUP_ESTABLISHED);
  return 0;
}

static void record_log(void *ctx, int level, const char *message) {
  assert(ctx == &mock && message && *message);
  if (level == 2)
    mock.warnings++;
}

static brj_escl_dnssd_t *start(bool no_bus, AvahiClientState initial_state) {
  memset(&mock, 0, sizeof(mock));
  mock.no_bus = no_bus;
  mock.initial_state = initial_state;
  brj_escl_dnssd_t *d = brj_escl_dnssd_start("Test Scanner", 8632, "test-uuid",
      8000, "/icon.png", record_log, &mock);
  advance(0);
  return d;
}

TEST(connecting_publishes_once_when_daemon_appears) {
  brj_escl_dnssd_t *d = start(false, AVAHI_CLIENT_CONNECTING);
  ASSERT_TRUE(d);
  ASSERT_TRUE(mock.flags & AVAHI_CLIENT_NO_FAIL);
  ASSERT_EQ_INT(mock.attempts, 1);
  ASSERT_TRUE(!mock.live_group && !mock.timer.armed);
  client_event(AVAHI_CLIENT_S_RUNNING);
  client_event(AVAHI_CLIENT_S_RUNNING);
  ASSERT_EQ_INT(mock.commits, 1);
  ASSERT_EQ_STR(mock.name, "Test Scanner");
  brj_escl_dnssd_stop(d);
}

TEST(missing_bus_retries_at_intervals_then_recovers) {
  brj_escl_dnssd_t *d = start(true, AVAHI_CLIENT_S_RUNNING);
  ASSERT_TRUE(d);
  ASSERT_EQ_INT(mock.attempts, 1);
  advance(4999);
  ASSERT_EQ_INT(mock.attempts, 1);
  advance(1);
  ASSERT_EQ_INT(mock.attempts, 2);
  ASSERT_EQ_INT(mock.warnings, 1);
  mock.no_bus = false;
  advance(4999);
  ASSERT_EQ_INT(mock.attempts, 2);
  advance(1);
  ASSERT_EQ_INT(mock.attempts, 3);
  ASSERT_EQ_INT(mock.commits, 1);
  ASSERT_TRUE(!mock.timer.armed);
  brj_escl_dnssd_stop(d);
}

TEST(disconnect_and_group_failure_recreate_on_poll_dispatch) {
  brj_escl_dnssd_t *d = start(false, AVAHI_CLIENT_S_RUNNING);
  ASSERT_TRUE(d);
  ASSERT_EQ_INT(mock.commits, 1);
  group_event(AVAHI_ENTRY_GROUP_COLLISION);
  ASSERT_EQ_INT(mock.commits, 2);
  ASSERT_TRUE(strcmp(mock.name, "Test Scanner") != 0);

  client_event(AVAHI_CLIENT_FAILURE);
  group_event(AVAHI_ENTRY_GROUP_FAILURE);
  ASSERT_EQ_INT(mock.clients_freed, 0);
  ASSERT_TRUE(mock.timer.armed);
  mock.initial_state = AVAHI_CLIENT_CONNECTING;
  advance(5000);
  ASSERT_EQ_INT(mock.clients_freed, 1);
  ASSERT_EQ_INT(mock.groups_freed, 1);
  ASSERT_EQ_INT(mock.attempts, 2);
  ASSERT_EQ_INT(mock.commits, 2);
  client_event(AVAHI_CLIENT_S_RUNNING);
  ASSERT_EQ_INT(mock.commits, 3);
  ASSERT_TRUE(strcmp(mock.name, "Test Scanner") != 0);

  group_event(AVAHI_ENTRY_GROUP_FAILURE);
  ASSERT_EQ_INT(mock.clients_freed, 1);
  mock.initial_state = AVAHI_CLIENT_S_RUNNING;
  advance(5000);
  ASSERT_EQ_INT(mock.clients_freed, 2);
  ASSERT_EQ_INT(mock.groups_freed, 2);
  ASSERT_EQ_INT(mock.attempts, 3);
  ASSERT_EQ_INT(mock.commits, 4);
  ASSERT_TRUE(!mock.timer.armed);
  brj_escl_dnssd_stop(d);
}

TEST(stop_with_retry_pending_after_synchronous_failure) {
  brj_escl_dnssd_t *d = start(false, AVAHI_CLIENT_FAILURE);
  ASSERT_TRUE(d);
  ASSERT_TRUE(mock.timer.armed);
  ASSERT_EQ_INT(mock.clients_freed, 0);
  brj_escl_dnssd_stop(d);
  advance(5000);
  ASSERT_EQ_INT(mock.attempts, 1);
  ASSERT_EQ_INT(mock.clients_freed, 1);
  ASSERT_EQ_INT(mock.commits, 0);
}

RUN_TESTS()
