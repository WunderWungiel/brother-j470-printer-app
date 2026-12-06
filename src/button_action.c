#define _GNU_SOURCE
#include "button_action.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define STEM_SIZE (sizeof(((brj_buttons_conf_t *)0)->folder) + 64)

static bool make_dirs(char *path) {
  for (char *p = path + 1; *p; p++) {
    if (*p != '/')
      continue;
    *p = '\0';
    int rc = mkdir(path, 0700);
    *p = '/';
    if (rc && errno != EEXIST)
      return false;
  }
  return !mkdir(path, 0700) || errno == EEXIST;
}

bool brj_button_file_stem(const char *folder, brj_skey_func_t f, const struct tm *when,
                          const char *ext, char *stem, size_t len) {
  char date[32], path[STEM_SIZE + 32];
  const char *name = brj_skey_func_name(f);
  size_t folder_len = strlen(folder);
  if (!name || !folder_len || !strftime(date, sizeof(date), "%Y-%m-%d-%H%M%S", when))
    return false;

  const char *separator = folder[folder_len - 1] == '/' ? "" : "/";
  for (int i = 1; i <= 99; i++) {
    int n = i == 1 ? snprintf(stem, len, "%s%s%s-%s", folder, separator, name, date) :
                     snprintf(stem, len, "%s%s%s-%s_%d", folder, separator, name, date, i);
    if (n < 0 || (size_t)n >= len)
      return false;
    n = snprintf(path, sizeof(path), "%s-1.%s", stem, ext);
    if (n < 0 || (size_t)n >= sizeof(path))
      return false;
    struct stat st;
    if (lstat(path, &st))
      return errno == ENOENT;
  }
  return false;
}

typedef struct {
  const char *stem, *ext, *staging;
  brj_out_format_t format;
  int pages;
  char error[256];
} output_t;

static bool write_page(void *ctx, const brj_scan_page_t *page) {
  output_t *out = ctx;
  char final[STEM_SIZE + 32], temp[STEM_SIZE + 16];
  snprintf(final, sizeof(final), "%s-%d.%s", out->stem, out->pages + 1, out->ext);
  snprintf(temp, sizeof(temp), "%s/page", out->staging);
  if (!brj_scan_page_write(page, out->format, temp, out->error, sizeof(out->error)))
    return false;
  // Publish a complete page without replacing an earlier scan or a symlink.
  if (renameat2(AT_FDCWD, temp, AT_FDCWD, final, RENAME_NOREPLACE)) {
    snprintf(out->error, sizeof(out->error), "%.190s: %s", final, strerror(errno));
    unlink(temp);
    return false;
  }
  out->pages++;
  return true;
}

typedef struct command_s {
  struct command_s *next;
  pid_t pid;
  const char *name;
  void (*log)(void *, int, const char *);
  void *log_ctx;
  const brj_buttons_cfg_t *owner;
} command_t;

static pthread_mutex_t command_mutex = PTHREAD_MUTEX_INITIALIZER;
static command_t *commands;

void brj_button_commands_stop_logging(const brj_buttons_cfg_t *c) {
  pthread_mutex_lock(&command_mutex);
  for (command_t *cmd = commands; cmd; cmd = cmd->next)
    if (cmd->owner == c) {
      cmd->log = NULL;
      cmd->owner = NULL;
    }
  pthread_mutex_unlock(&command_mutex);
}

static void *reap_command(void *ctx) {
  command_t *cmd = ctx;
  // The spawner holds this mutex until the PID and list entry are ready.
  pthread_mutex_lock(&command_mutex);
  pid_t pid = cmd->pid;
  pthread_mutex_unlock(&command_mutex);
  if (pid > 0) {
    int status;
    pid_t waited;
    do {
      waited = waitpid(pid, &status, 0);
    } while (waited < 0 && errno == EINTR);

    char msg[128];
    int level = 2;
    if (waited < 0) {
      snprintf(msg, sizeof(msg), "Button %s: waitpid: %s", cmd->name, strerror(errno));
    } else if (WIFEXITED(status)) {
      int code = WEXITSTATUS(status);
      level = code == 0 ? 1 : 2;
      snprintf(msg, sizeof(msg), "Button %s: command exited with status %d", cmd->name, code);
    } else {
      snprintf(msg, sizeof(msg), "Button %s: command killed by signal %d",
               cmd->name, WTERMSIG(status));
    }

    pthread_mutex_lock(&command_mutex);
    command_t **entry = &commands;
    while (*entry != cmd)
      entry = &(*entry)->next;
    *entry = cmd->next;
    if (cmd->log)
      cmd->log(cmd->log_ctx, level, msg);
    pthread_mutex_unlock(&command_mutex);
  }
  free(cmd);
  return NULL;
}

static int spawn_command(const brj_buttons_cfg_t *c, const char *name, const char *folder,
                         char *const argv[], char *const env[]) {
  posix_spawn_file_actions_t actions;
  int rc = posix_spawn_file_actions_init(&actions);
  if (rc)
    return rc;
  rc = posix_spawn_file_actions_addchdir_np(&actions, folder);
  if (!rc)
    rc = posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);

  if (!rc)
    rc = posix_spawn_file_actions_addclosefrom_np(&actions, STDERR_FILENO + 1);

  command_t *cmd = rc ? NULL : calloc(1, sizeof(*cmd));
  if (!rc && !cmd)
    rc = ENOMEM;
  if (!rc) {
    cmd->name = name;
    cmd->log = c->log;
    cmd->log_ctx = c->log_ctx;
    cmd->owner = c;
    pthread_t thread;
    pthread_mutex_lock(&command_mutex);
    rc = pthread_create(&thread, NULL, reap_command, cmd);
    if (!rc) {
      pthread_detach(thread);
      pid_t pid;
      rc = posix_spawn(&pid, argv[0], &actions, NULL, argv, env);
      if (!rc) {
        cmd->pid = pid;
        cmd->next = commands;
        commands = cmd;
      }
    } else {
      free(cmd);
    }
    pthread_mutex_unlock(&command_mutex);
  }
  posix_spawn_file_actions_destroy(&actions);
  return rc;
}

static void run_command(const brj_buttons_cfg_t *c, const char *name, const char *folder,
                        const char *command, const output_t *out) {
  size_t env_count = 0;
  while (environ[env_count])
    env_count++;
  char **env = calloc(env_count + 2, sizeof(*env));
  char **argv = calloc((size_t)out->pages + 5, sizeof(*argv));
  int rc = ENOMEM, built = 0;
  if (env && argv) {
    char button[32];
    snprintf(button, sizeof(button), "BRJ_BUTTON=%s", name);
    size_t i = 0;
    for (size_t j = 0; j < env_count; j++)
      if (strncmp(environ[j], "BRJ_BUTTON=", sizeof("BRJ_BUTTON=") - 1))
        env[i++] = environ[j];
    env[i] = button;
    argv[0] = "/bin/sh";
    argv[1] = "-c";
    argv[2] = (char *)command;
    argv[3] = "brother-j470";
    for (; built < out->pages; built++)
      if (asprintf(&argv[4 + built], "%s-%d.%s", out->stem, built + 1, out->ext) < 0)
        break;
    if (built == out->pages)
      rc = spawn_command(c, name, folder, argv, env);
  }
  for (int i = 0; i < built; i++)
    free(argv[4 + i]);
  free(argv);
  free(env);

  if (rc && c->log) {
    char msg[256];
    snprintf(msg, sizeof(msg), "Button %s: unable to start command: %s", name, strerror(rc));
    c->log(c->log_ctx, 2, msg);
  }
}

brj_scan_result_t brj_button_run(const brj_buttons_cfg_t *c, const brj_buttons_conf_t *conf,
    brj_skey_func_t f, const char *host, bool (*canceled)(void *), void *cancel_ctx,
    const struct tm *when, int *pages, char *err, size_t errlen) {
  *pages = 0;
  char folder[sizeof(conf->folder)], stem[STEM_SIZE], staging[STEM_SIZE];
  if (conf->folder[0] != '/') {
    snprintf(err, errlen, "Scan folder must be an absolute path");
    return BRJ_SCAN_ERR_SINK;
  }
  strcpy(folder, conf->folder);
  snprintf(staging, sizeof(staging), "%s/.brj-scan-XXXXXX", folder);
  if (!make_dirs(folder) || !mkdtemp(staging)) {
    snprintf(err, errlen, "%s: %s", folder, strerror(errno));
    return BRJ_SCAN_ERR_SINK;
  }

  const brj_button_action_t *action = &conf->action[f];
  const char *ext = action->format == BRJ_OUT_PNG ? "png" : "jpg";
  if (!brj_button_file_stem(folder, f, when, ext, stem, sizeof(stem))) {
    snprintf(err, errlen, "No available scan filename in %s", folder);
    rmdir(staging);
    return BRJ_SCAN_ERR_SINK;
  }

  brj_scan_opts_t opts;
  brj_scan_opts_default(&opts);
  opts.port = c->scan_port;
  opts.canceled = canceled;
  opts.cancel_ctx = cancel_ctx;
  brj_scan_request_t request;
  brj_scan_request_default(&request);
  request.source = action->source;
  request.mode = action->mode;
  request.dpi = action->dpi;

  output_t out = {.stem = stem, .ext = ext, .staging = staging, .format = action->format};
  brj_scan_result_t result = c->run(c->model, host, &opts, &request, write_page, &out, err, errlen);
  rmdir(staging);
  *pages = out.pages;
  if (result == BRJ_SCAN_ERR_SINK && out.error[0])
    snprintf(err, errlen, "%s", out.error);
  if (result == BRJ_SCAN_OK && out.pages && action->command[0])
    run_command(c, brj_skey_func_name(f), folder, action->command, &out);
  return result;
}
