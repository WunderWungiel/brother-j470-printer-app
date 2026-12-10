// SPDX-License-Identifier: GPL-3.0-or-later
#define _POSIX_C_SOURCE 200809L
#include "button_action.h"
#include "test.h"

#include <fcntl.h>
#include <stdlib.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

static const struct tm when = {.tm_year = 126, .tm_mon = 11, .tm_mday = 6,
                              .tm_hour = 14, .tm_min = 30, .tm_sec = 5};
static struct {
  int calls, pages;
  brj_scan_result_t result;
  brj_scan_request_t request;
} scan;

static brj_scan_result_t run(const brj_model_t *model, const char *host,
    const brj_scan_opts_t *opts, const brj_scan_request_t *request,
    brj_scan_page_fn sink, void *ctx, char *err, size_t errlen) {
  (void)model;
  (void)host;
  (void)opts;
  (void)err;
  (void)errlen;
  scan.calls++;
  scan.request = *request;
  for (int i = 1; i <= scan.pages; i++) {
    const brj_scan_px_area_t area = {0, 0, 4, 1};
    const uint8_t row[] = {40, 80, 160, 240};
    brj_scan_chunk_t chunk = {BRJ_CHUNK_RAW_ROW, 0x40, i, 0, row, sizeof(row), 12 + sizeof(row)};
    brj_scan_page_t *page = brj_scan_page_new(i, BRJ_SCAN_GRAY, 300, &area, false);
    bool ok = page && brj_scan_page_add(page, &chunk);
    if (ok)
      ok = brj_scan_page_finish(page) && sink && sink(ctx, page);
    brj_scan_page_free(page);
    if (!ok)
      return BRJ_SCAN_ERR_SINK;
  }
  return scan.result;
}

static char root[64], err[256];
static brj_buttons_conf_t conf;
static int pages;

static bool setup(void) {
  strcpy(root, "/tmp/brj action $XXXXXX");
  if (!mkdtemp(root))
    return false;
  brj_buttons_conf_default(&conf, root, "test");
  strcpy(conf.folder, root);
  memset(&scan, 0, sizeof(scan));
  scan.pages = 3;
  conf.action[BRJ_SKEY_FILE].format = BRJ_OUT_PNG;
  return true;
}

static brj_scan_result_t press(brj_skey_func_t f) {
  brj_buttons_cfg_t cfg = {.run = run, .model = brj_model_j470dw()};
  return brj_button_run(&cfg, &conf, f, "127.0.0.1", NULL, NULL,
                        &when, &pages, err, sizeof(err));
}

static int remove_scan_folder(const char *folder) {
  char staging[160];
  snprintf(staging, sizeof(staging), "%s/.brother-j470-staging", folder);
  if (rmdir(staging))
    return -1;
  return rmdir(folder);
}

static bool wait_for_file(const char *path, int ticks) {
  struct timespec delay = {.tv_nsec = 10000000};
  for (int i = 0; i < ticks; i++) {
    if (access(path, F_OK) == 0)
      return true;
    nanosleep(&delay, NULL);
  }
  return false;
}

TEST(scan_writes_numbered_files) {
  ASSERT_TRUE(setup());
  ASSERT_EQ_INT(press(BRJ_SKEY_FILE), BRJ_SCAN_OK);
  ASSERT_EQ_INT(pages, 3);
  for (int i = 1; i <= 3; i++) {
    char path[128], sig[8];
    snprintf(path, sizeof(path), "%s/file-2026-12-06-143005-%d.png", root, i);
    FILE *fp = fopen(path, "rb");
    ASSERT_TRUE(fp);
    size_t n = fread(sig, 1, sizeof(sig), fp);
    fclose(fp);
    unlink(path);
    ASSERT_EQ_INT(n, 8);
    ASSERT_TRUE(!memcmp(sig, "\x89PNG\r\n\x1a\n", 8));
  }
  ASSERT_EQ_INT(remove_scan_folder(root), 0);
}

TEST(request_follows_action) {
  ASSERT_TRUE(setup());
  scan.pages = 0;
  conf.action[BRJ_SKEY_FILE].source = BRJ_SCAN_SRC_FLATBED;
  conf.action[BRJ_SKEY_FILE].mode = BRJ_SCAN_GRAY;
  conf.action[BRJ_SKEY_FILE].dpi = 600;
  ASSERT_EQ_INT(press(BRJ_SKEY_FILE), BRJ_SCAN_OK);
  ASSERT_EQ_INT(scan.request.source, BRJ_SCAN_SRC_FLATBED);
  ASSERT_EQ_INT(scan.request.mode, BRJ_SCAN_GRAY);
  ASSERT_EQ_INT(scan.request.dpi, 600);
  ASSERT_EQ_INT(scan.request.brightness, 50);
  ASSERT_EQ_INT(scan.request.contrast, 50);
  const brj_scan_area_t whole_source = {0};
  ASSERT_TRUE(!memcmp(&scan.request.area, &whole_source, sizeof(whole_source)));
  ASSERT_EQ_INT(remove_scan_folder(root), 0);
}

TEST(stem_avoids_existing_file) {
  ASSERT_TRUE(setup());
  char path[128], first[128], stem[128], expected[128];
  snprintf(first, sizeof(first), "%s/image-2026-12-06-143005-1.jpg", root);
  ASSERT_EQ_INT(symlink("missing-target", first), 0);
  ASSERT_TRUE(brj_button_file_stem(root, BRJ_SKEY_IMAGE, &when, "jpg", stem, sizeof(stem)));
  snprintf(expected, sizeof(expected), "%s/image-2026-12-06-143005_2", root);
  ASSERT_EQ_STR(stem, expected);
  snprintf(path, sizeof(path), "%s/image-2026-12-06-143005_2-1.jpg", root);
  FILE *fp = fopen(path, "w");
  ASSERT_TRUE(fp);
  fclose(fp);
  ASSERT_TRUE(brj_button_file_stem(root, BRJ_SKEY_IMAGE, &when, "jpg", stem, sizeof(stem)));
  snprintf(expected, sizeof(expected), "%s/image-2026-12-06-143005_3", root);
  ASSERT_EQ_STR(stem, expected);
  unlink(path);
  unlink(first);
  ASSERT_EQ_INT(rmdir(root), 0);
}

TEST(later_page_collision_picks_new_stem) {
  ASSERT_TRUE(setup());
  char path[160], expected[160];
  snprintf(path, sizeof(path), "%s/file-2026-12-06-143005-2.png", root);
  FILE *fp = fopen(path, "w");
  ASSERT_TRUE(fp);
  ASSERT_TRUE(fputs("keep me", fp) >= 0);
  ASSERT_EQ_INT(fclose(fp), 0);
  ASSERT_EQ_INT(press(BRJ_SKEY_FILE), BRJ_SCAN_OK);
  ASSERT_EQ_INT(pages, 3);

  // The earlier file is untouched...
  fp = fopen(path, "r");
  ASSERT_TRUE(fp);
  char content[16];
  ASSERT_EQ_STR(fgets(content, sizeof(content), fp), "keep me");
  fclose(fp);
  ASSERT_EQ_INT(unlink(path), 0);

  // ...and the press moved to a fresh stem instead of failing.
  for (int i = 1; i <= 3; i++) {
    snprintf(expected, sizeof(expected), "%s/file-2026-12-06-143005_2-%d.png", root, i);
    ASSERT_TRUE(access(expected, F_OK) == 0);
    ASSERT_EQ_INT(unlink(expected), 0);
  }
  ASSERT_EQ_INT(remove_scan_folder(root), 0);
}

TEST(interrupted_page_writes_are_cleaned_up) {
  ASSERT_TRUE(setup());
  char dir[160], path[200];
  snprintf(dir, sizeof(dir), "%s/.brother-j470-staging", root);
  ASSERT_EQ_INT(mkdir(dir, 0700), 0);
  const char *names[] = {"page", "page.part"};
  for (size_t i = 0; i < sizeof(names) / sizeof(*names); i++) {
    snprintf(path, sizeof(path), "%s/%s", dir, names[i]);
    FILE *fp = fopen(path, "w");
    ASSERT_TRUE(fp);
    ASSERT_TRUE(fputs("interrupted page", fp) >= 0);
    ASSERT_EQ_INT(fclose(fp), 0);
  }
  scan.pages = 0;
  ASSERT_EQ_INT(press(BRJ_SKEY_FILE), BRJ_SCAN_OK);
  ASSERT_EQ_INT(rmdir(dir), 0);
  ASSERT_EQ_INT(rmdir(root), 0);
}

TEST(staging_cleanup_leaves_other_directories_alone) {
  ASSERT_TRUE(setup());
  char dir[160];
  snprintf(dir, sizeof(dir), "%s/.brj-scan-unrelated", root);
  ASSERT_EQ_INT(mkdir(dir, 0700), 0);
  scan.pages = 0;
  ASSERT_EQ_INT(press(BRJ_SKEY_FILE), BRJ_SCAN_OK);
  ASSERT_EQ_INT(rmdir(dir), 0);
  ASSERT_EQ_INT(remove_scan_folder(root), 0);
}

TEST(active_staging_is_left_alone) {
  ASSERT_TRUE(setup());
  char dir[160], path[200];
  snprintf(dir, sizeof(dir), "%s/.brother-j470-staging", root);
  ASSERT_EQ_INT(mkdir(dir, 0700), 0);
  int fd = open(dir, O_RDONLY | O_DIRECTORY);
  ASSERT_TRUE(fd >= 0);
  ASSERT_EQ_INT(flock(fd, LOCK_EX | LOCK_NB), 0);
  snprintf(path, sizeof(path), "%s/page.part", dir);
  FILE *fp = fopen(path, "w");
  ASSERT_TRUE(fp);
  ASSERT_EQ_INT(fclose(fp), 0);
  brj_scan_result_t result = press(BRJ_SKEY_FILE);
  close(fd);
  ASSERT_EQ_INT(result, BRJ_SCAN_ERR_SINK);
  ASSERT_EQ_INT(scan.calls, 0);
  ASSERT_EQ_INT(unlink(path), 0);
  ASSERT_EQ_INT(remove_scan_folder(root), 0);
}

TEST(rejects_bad_arguments) {
  ASSERT_TRUE(setup());
  scan.pages = 0;
  char stem[128];
  ASSERT_TRUE(!brj_button_file_stem(NULL, BRJ_SKEY_FILE, &when, "png", stem, sizeof(stem)));
  ASSERT_TRUE(!brj_button_file_stem(root, BRJ_SKEY_FILE, NULL, "png", stem, sizeof(stem)));
  ASSERT_TRUE(!brj_button_file_stem(root, BRJ_SKEY_FUNC_COUNT, &when, "png", stem, sizeof(stem)));
  ASSERT_EQ_INT(press(BRJ_SKEY_FUNC_COUNT), BRJ_SCAN_ERR_SINK);
  ASSERT_EQ_INT(scan.calls, 0);

  brj_buttons_cfg_t cfg = {.run = run, .model = brj_model_j470dw()};
  ASSERT_EQ_INT(brj_button_run(&cfg, &conf, BRJ_SKEY_FILE, "127.0.0.1", NULL, NULL,
                               NULL, &pages, err, sizeof(err)), BRJ_SCAN_ERR_SINK);
  ASSERT_EQ_INT(scan.calls, 0);
  ASSERT_EQ_INT(rmdir(root), 0);
}

TEST(folder_created) {
  ASSERT_TRUE(setup());
  scan.pages = 0;
  snprintf(conf.folder, sizeof(conf.folder), "%s/a/b", root);
  ASSERT_EQ_INT(press(BRJ_SKEY_FILE), BRJ_SCAN_OK);
  struct stat st;
  ASSERT_EQ_INT(stat(conf.folder, &st), 0);
  ASSERT_EQ_INT(st.st_mode & 0777, 0700);
  ASSERT_EQ_INT(remove_scan_folder(conf.folder), 0);
  snprintf(conf.folder, sizeof(conf.folder), "%s/a", root);
  ASSERT_EQ_INT(rmdir(conf.folder), 0);
  ASSERT_EQ_INT(rmdir(root), 0);
}

TEST(command_gets_files_as_args) {
  ASSERT_TRUE(setup());
  scan.pages = 2;
  strcpy(conf.action[BRJ_SKEY_OCR].command,
         "printf '%s\\n' \"$BRJ_BUTTON\" \"$@\" > args.tmp && mv args.tmp args.txt");
  ASSERT_EQ_INT(press(BRJ_SKEY_OCR), BRJ_SCAN_OK);
  char path[128];
  snprintf(path, sizeof(path), "%s/args.txt", root);
  ASSERT_TRUE(wait_for_file(path, 200));
  FILE *fp = fopen(path, "r");
  ASSERT_TRUE(fp);
  char line[128], expected[128];
  ASSERT_EQ_STR(fgets(line, sizeof(line), fp), "ocr\n");
  for (int i = 1; i <= 2; i++) {
    snprintf(expected, sizeof(expected), "%s/ocr-2026-12-06-143005-%d.png", root, i);
    ASSERT_EQ_INT(unlink(expected), 0);
    ASSERT_EQ_STR(fgets(line, sizeof(line), fp), strcat(expected, "\n"));
  }
  ASSERT_EQ_INT(fgetc(fp), EOF);
  fclose(fp);
  unlink(path);
  ASSERT_EQ_INT(remove_scan_folder(root), 0);
}

TEST(no_command_on_failure) {
  ASSERT_TRUE(setup());
  scan.pages = 1;
  scan.result = BRJ_SCAN_ERR_IO;
  strcpy(conf.action[BRJ_SKEY_OCR].command, "touch args.txt");
  ASSERT_EQ_INT(press(BRJ_SKEY_OCR), BRJ_SCAN_ERR_IO);
  ASSERT_EQ_INT(pages, 1);
  char path[128];
  snprintf(path, sizeof(path), "%s/args.txt", root);
  ASSERT_TRUE(!wait_for_file(path, 100));
  snprintf(path, sizeof(path), "%s/ocr-2026-12-06-143005-1.png", root);
  ASSERT_EQ_INT(unlink(path), 0);
  ASSERT_EQ_INT(remove_scan_folder(root), 0);
}

TEST(empty_command_spawns_nothing) {
  ASSERT_TRUE(setup());
  scan.pages = 1;
  ASSERT_EQ_INT(press(BRJ_SKEY_FILE), BRJ_SCAN_OK);
  ASSERT_EQ_INT(pages, 1);
  char path[128];
  snprintf(path, sizeof(path), "%s/file-2026-12-06-143005-1.png", root);
  ASSERT_EQ_INT(unlink(path), 0);
  ASSERT_EQ_INT(remove_scan_folder(root), 0);
}

TEST(unwritable_folder_fails_cleanly) {
  if (!geteuid())
    return;
  ASSERT_TRUE(setup());
  ASSERT_EQ_INT(chmod(root, 0500), 0);
  snprintf(conf.folder, sizeof(conf.folder), "%s/bad", root);
  ASSERT_EQ_INT(press(BRJ_SKEY_FILE), BRJ_SCAN_ERR_SINK);
  ASSERT_TRUE(strstr(err, conf.folder));
  ASSERT_EQ_INT(scan.calls, 0);
  ASSERT_EQ_INT(chmod(root, 0700), 0);
  ASSERT_EQ_INT(rmdir(root), 0);
}

RUN_TESTS()
