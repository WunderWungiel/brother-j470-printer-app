// SPDX-License-Identifier: GPL-3.0-or-later
// plaindots color|mono WIDTH HEIGHT < RGB > DOTS
//
// Runs the plain-paper kernel on a bare 600 dpi area the way Brother's Linux
// filter does: any size, no paper around it, one band for the whole page.
// Writes HEIGHT/2 rows of C, M, Y, K, WIDTH/2 bytes each. For
// test_plain_exact.py.
#include "brj.h"
#include "plain.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static size_t row_bytes;

static bool row(void *ctx, const uint8_t *const *planes, const brj_ink_row_t *ink) {
  (void)ctx, (void)ink;
  static const uint8_t blank[8192];
  for (int i = 0; i < 4; i++)
    if (fwrite(planes[i] ? planes[i] : blank, 1, row_bytes, stdout) != row_bytes)
      return false;
  return true;
}

int main(int argc, char **argv) {
  if (argc != 4)
    return 2;
  brj_hbp_request_t rq = {.media = "iso_a4_210x297mm", .media_type = "stationery",
                          .color = !strcmp(argv[1], "color"),
                          .quality = IPP_QUALITY_NORMAL};
  brj_hbp_settings_t s;
  char err[256];
  if (!brj_hbp_resolve(brj_model_j470dw(), &rq, &s, err, sizeof err))
    return 1;
  s.src_width = s.width_px = (unsigned)atoi(argv[2]);
  s.src_height = s.band_lines = (unsigned)atoi(argv[3]);
  s.row_bytes = row_bytes = s.src_width / 2;
  if (row_bytes == 0 || row_bytes > 8192 || s.src_width % 8)
    return 2;
  brj_page_t *page = brj_page_new(s.src_width, s.src_height, 600, 3);
  uint8_t *line = malloc(3 * (size_t)s.src_width);
  brj_plain_t *p = brj_plain_new(&s, NULL);
  if (!page || !line || !p)
    return 1;
  for (unsigned y = 0; y < s.src_height; y++)
    if (fread(line, 3, s.src_width, stdin) != s.src_width || !brj_page_line(page, line))
      return 1;
  const brj_kernel_out_t out = {.row = row};
  bool ok = brj_plain_page(p, page, false, &out) && !fflush(stdout);
  brj_plain_free(p);
  brj_page_free(page);
  free(line);
  return !ok;
}
