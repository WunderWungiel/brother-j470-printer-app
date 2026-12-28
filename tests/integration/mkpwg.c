// SPDX-License-Identifier: GPL-3.0-or-later
// Writes an N-page (default 1) A4 sRGB 8-bit PWG raster (URF, if the name ends
// in .urf) at 300 dpi (or
// argv[3] dpi) to argv[1]: a colour gradient, enough for the service smoke test to print
// through.
#include <cups/raster.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char **argv) {
  if (argc < 2 || argc > 4) {
    fprintf(stderr, "usage: mkpwg out.pwg [pages [dpi]]\n");
    return 2;
  }
  int pages = argc >= 3 ? atoi(argv[2]) : 1;
  int dpi = argc == 4 ? atoi(argv[3]) : 300;
  int fd = open(argv[1], O_WRONLY | O_CREAT | O_TRUNC, 0644);
  if (fd < 0) {
    perror(argv[1]);
    return 1;
  }
  const char *ext = strrchr(argv[1], '.');
  bool urf = ext && strcmp(ext, ".urf") == 0;
  cups_raster_t *ras =
      cupsRasterOpen(fd, urf ? CUPS_RASTER_WRITE_APPLE : CUPS_RASTER_WRITE_PWG);
  if (!ras)
    return 1;
  cups_page_header2_t h;
  unsigned char *line = NULL;
  for (int page = 0; page < pages; page++) {
    if (!cupsRasterInitPWGHeader(&h, pwgMediaForPWG("iso_a4_210x297mm"),
                                 "srgb_8", dpi, dpi, "one-sided", NULL) ||
        !cupsRasterWriteHeader2(ras, &h)) {
      fprintf(stderr, "mkpwg: header: %s\n", cupsLastErrorString());
      return 1;
    }
    if (!line && !(line = malloc(h.cupsBytesPerLine)))
      return 1;
    for (unsigned y = 0; y < h.cupsHeight; y++) {
      for (unsigned x = 0; x < h.cupsWidth; x++) {
        line[3 * x] = (unsigned char)(x * 255 / h.cupsWidth);
        line[3 * x + 1] = (unsigned char)(y * 255 / h.cupsHeight);
        line[3 * x + 2] = 128;
      }
      if (cupsRasterWritePixels(ras, line, h.cupsBytesPerLine) !=
          h.cupsBytesPerLine)
        return 1;
    }
  }
  free(line);
  cupsRasterClose(ras);
  return close(fd) == 0 ? 0 : 1;
}
