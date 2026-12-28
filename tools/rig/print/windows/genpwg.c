// SPDX-License-Identifier: GPL-3.0-or-later
// Draws the same test pages as matrix.cs, as a PWG raster.
//
// usage: genpwg OUT PAGE_W PAGE_H W H X Y SCALE PATTERN PAGES upright|turn
//
// The page is PAGE_W x PAGE_H pixels at 600/SCALE dpi, white except for the
// W x H printable area at X, Y. "turn" draws a landscape page (H x W) and
// turns it the way the driver does: portrait (x, y) is landscape (H - 1 - y, x).
// PATTERN: pat, blank2 (page 2 is white), gap, dtest, gapd, lines, or xRRGGBB (pat
// with this first pixel, which colour enhancement measures).
#include <cups/raster.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define WHITE 0xffffffu

// ---- patterns: keep identical to matrix.cs ----------------------------------

static uint32_t hash(int x, int y, int page) {
  uint32_t q = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u +
               (uint32_t)page * 2246822519u;
  q = (q ^ (q >> 13)) * 1274126177u;
  return q ^ (q >> 16);
}

static uint32_t pat(int x, int y, int W, int H, int s, int page) {
  int m = 60 * s;
  if ((x < m || x >= W - m) && (y < m || y >= H - m))
    return 0;
  if (x == y)
    return 0;
  if (x < 20 * s || x >= W - 20 * s)
    return WHITE;
  int t = y * 100 / H;
  if (t >= 10 && t < 20) {
    uint32_t q = hash(x / (40 * s), y / (40 * s), page);
    if ((q >> 24 & 7) == 0)
      return (q & 255) * 0x10101u;
    if ((q >> 24 & 31) == 9)
      return 0;
    return q & 0xffffff;
  }
  if (t >= 30 && t < 36)
    return hash(x, y, page) & 0xffffff;
  if (t >= 45 && t < 55)
    return (uint32_t)(x * 255 / W) << 16 |
           (uint32_t)((y - 45 * H / 100) * 255 / (H / 10 + 1)) << 8 |
           (uint32_t)((x + y) / s & 255);
  if (t >= 65 && t < 67)
    return 0;
  if (t >= 70 && t < 72)
    return (uint32_t)(x * 255 / W) * 0x10101u;
  return WHITE;
}

static uint32_t gap(int x, int y, int W, int H, int s, int page) {
  if (y >= 700 && y < 1000 && x >= 500 && x < 3000)
    return hash(x / 3, y / 3, page) & 0xffffff;
  if (y >= 2100 && y < 2400 && x >= 1000 && x < 4800)
    return hash(x / 5, y / 5, page) & 0xffffff;
  if (y >= 4500 && y < 6700 && x >= 40 && x < 4000)
    return pat(x, y - 4500, W, H / 3, s, page);
  return WHITE;
}

static uint32_t dtest(int x, int y) {
  int d = y / 2, q = d / 209, r = d % 209;
  if (x < 8)
    return 0;
  switch (q) {
  case 0: return r >= 192 ? 0x5a5aff : WHITE;
  case 1: return r >= 192 ? 0x4a4aff : WHITE;
  case 2: return r < 16 ? 0x5959ff : WHITE;
  case 3: return r >= 16 && r < 32 ? 0x5959ff : WHITE;
  case 4: return r >= 16 && r < 32 && x >= 4753 ? 0x4040ff : WHITE;
  case 5: return r >= 16 && r < 32 && x >= 4753 ? 0x808080 : WHITE;
  case 6: return r >= 207 ? 0 : r >= 16 && r < 18 ? 0xff : WHITE;
  case 7: return r >= 191 && r < 207 ? 0x5353ff : WHITE;
  case 8: return r >= 192 && r < 208 ? 0x5353ff : WHITE;
  case 9: return r >= 15 && r < 31 ? 0x5353ff : WHITE;
  case 10: return r >= 8 && r < 24 ? 0x808080 : WHITE;
  case 11: return r < 15 ? 0x5353ff : WHITE;
  case 12: return r >= 1 && r < 16 ? 0x5353ff : WHITE;
  case 13: return r >= 205 ? 0xff : WHITE;
  case 14: return r >= 191 ? 0x5a5aff : WHITE;
  case 15: return r >= 100 && r < 150 ? 0x6e6eff : WHITE;
  case 16: return r >= 80 ? 0x2020ff : WHITE;
  default: return WHITE;
  }
}

static uint32_t gapd(int x, int y) {
  int d = y / 2;
  if (x < 900 && (d == 160 || d == 700 || d == 1210 || d == 1890 || d == 2570))
    return 0;
  if ((d >= 352 && d < 368) || (d >= 892 && d < 908))
    return 0x4040ff;
  if ((d >= 1401 && d < 1417) || (d >= 2752 && d < 2766))
    return 0x5353ff;
  if (d >= 2066 && d < 2082)
    return 0x5555ff;
  return WHITE;
}

// Fine lines, checks and coarse screens of one and two pixels.
static uint32_t lines(int x, int y, int W, int H) {
  if (x < 200 || x >= W - 200)
    return WHITE;
  switch (y * 10 / H) {
  case 1: return x % 4 == 0 ? 0 : WHITE;
  case 2: return y % 4 == 0 ? 0 : WHITE;
  case 3: return (x + y) % 6 == 0 ? 0xc00000 : WHITE;
  case 4: return ((x + y) & 1) == 0 ? 0 : WHITE;
  case 5: return (x & 1) == 0 && (y & 1) == 0 ? 0x0000ff : WHITE;
  case 6: return x % 8 < 2 ? 0x808080 : 0xf0f0f0;
  case 7: return y % 6 < 2 ? 0x208040 : WHITE;
  case 8: return (((x >> 1) + (y >> 1)) & 1) == 0 ? 0x4040ff : 0xffff80;
  }
  return WHITE;
}


  // Mode fSEED: zones of random kinds, sizes and colours.
  static uint32_t Fz(int x, int y, int W, int H, uint32_t seed, int page) {
    {
    int z = y * 14 / H; uint32_t h = hash(z * 7 + 3, (int)seed, page);
    uint32_t kind = h % 13; int x0 = (int)((h >> 8) % (uint32_t)(W / 2)), x1 = x0 + 1 + (int)((h >> 5) % (uint32_t)(W - x0));
    if ((h >> 28) < 3) x1 = x0 + 1 + (int)(h >> 20 & 63);
    if ((h >> 28) == 5) { x0 = 0; x1 = W; }
    if (x1 > W) x1 = W;
    if (x < x0 || x >= x1) return 0xffffffu;
    uint32_t c1 = hash(z, page, (int)seed + 1) & 0xffffffu; int yy = y - z * H / 14, zh = H / 14 + 1;
    switch (kind) {
    case 0: case 1: return 0xffffffu;
    case 2: return c1;
    case 3: return ((uint32_t)((x - x0) * 255 / (x1 - x0)) << 16) | ((uint32_t)(yy * 255 / zh) << 8) | (c1 & 255);
    case 4: return hash(x, y, (int)seed + page) & 0xffffffu;
    case 5: return hash(x / 23, y / 17, (int)seed + page) & 0xffffffu;
    case 6: { uint32_t k = hash(x / 9, y / 9, (int)seed) & 7; return k == 0 ? 0x000000u : k == 1 ? 0xff0000u : k == 2 ? 0x00ff00u : k == 3 ? 0x0000ffu : 0xffffffu; }
    case 7: return 0xffffffu - (hash(x / 11, y / 11, (int)seed) & 0x030303u);
    case 8: return (hash(x / 5, y / 7, (int)seed) & 3) == 0 ? 0x000000u : 0xffffffu;
    case 9: return (uint32_t)((yy * 256 / zh) & 255) * 0x010101u;
    case 10: return (x + y * 3) % 11 < 2 ? c1 : 0xffffffu;
    case 11: return yy > zh / 3 && yy < zh / 3 + 5 ? (c1 & 0x3f3f3fu) : 0xffffffu;
    default: { uint32_t a = (uint32_t)((x - x0) * 255 / (x1 - x0)); return ((c1 >> 16 & 255) * a / 255) << 16 | ((c1 >> 8 & 255) * a / 255) << 8 | (255 - a); }
    }
    }
  }

static const char *const names[] = {"pat", "blank2", "gap", "dtest", "gapd", "lines"};
static int fz; static uint32_t fseed;
enum { PAT, BLANK2, GAP, DTEST, GAPD, LINES, NUM_PATTERNS, FIRST = NUM_PATTERNS };

static uint32_t first; // of kind FIRST

static uint32_t pixel(int kind, int x, int y, int W, int H, int s, int page) {
  if (fz) return Fz(x, y, W, H, fseed, page);
  if (kind == FIRST && x == 0 && y == 0)
    return first;
  switch (kind) {
  case GAP: return gap(x, y, W, H, s, page);
  case DTEST: return dtest(x, y);
  case GAPD: return gapd(x, y);
  case LINES: return lines(x, y, W, H);
  default: return pat(x, y, W, H, s, page);
  }
}

// ---- raster -------------------------------------------------------------------

static bool number(const char *s, int min, int max, int *out) {
  char *end;
  long v = strtol(s, &end, 10);
  if (!*s || *end || v < min || v > max)
    return false;
  *out = (int)v;
  return true;
}

int main(int argc, char **argv) {
  int v[7], pages, kind = 0;
  bool ok = argc == 12;
  for (int i = 0; ok && i < 7; i++)
    ok = number(argv[2 + i], i < 4 ? 1 : 0, 20000, &v[i]);
  ok = ok && number(argv[10], 1, 99, &pages);
  if (ok && argv[9][0] == 'f') { fz = 1; fseed = (uint32_t)atoi(argv[9] + 1); argv[9] = "pat"; }
  while (ok && kind < NUM_PATTERNS && strcmp(argv[9], names[kind]) != 0)
    kind++;
  if (ok && kind == NUM_PATTERNS && argv[9][0] == 'x' && strlen(argv[9]) == 7) {
    char *end;
    first = (uint32_t)strtoul(argv[9] + 1, &end, 16);
    ok = !*end;
  } else
    ok = ok && kind < NUM_PATTERNS;
  ok = ok && (v[6] == 1 || v[6] == 2);
  bool turn = ok && strcmp(argv[11], "turn") == 0;
  if (!ok || (!turn && strcmp(argv[11], "upright") != 0) || v[2] + v[4] > v[0] ||
      v[3] + v[5] > v[1]) {
    fputs("usage: genpwg OUT PAGE_W PAGE_H W H X Y SCALE PATTERN PAGES "
          "upright|turn\n", stderr);
    return 2;
  }
  const int W = v[2], H = v[3], X = v[4], Y = v[5];
  const unsigned dpi = 600u / (unsigned)v[6];
  const int s = (int)dpi / 150;

  int fd = open(argv[1], O_WRONLY | O_CREAT | O_TRUNC, 0644);
  cups_raster_t *ras = fd < 0 ? NULL : cupsRasterOpen(fd, CUPS_RASTER_WRITE_PWG);
  if (!ras) {
    perror(argv[1]);
    return 1;
  }
  cups_page_header2_t h;
  memset(&h, 0, sizeof h);
  strcpy(h.MediaClass, "PwgRaster");
  h.HWResolution[0] = h.HWResolution[1] = dpi;
  h.NumCopies = 1;
  h.cupsWidth = (unsigned)v[0], h.cupsHeight = (unsigned)v[1];
  h.PageSize[0] = h.cupsWidth * 72 / dpi, h.PageSize[1] = h.cupsHeight * 72 / dpi;
  h.cupsBitsPerColor = 8, h.cupsBitsPerPixel = 24, h.cupsNumColors = 3;
  h.cupsBytesPerLine = h.cupsWidth * 3;
  h.cupsColorSpace = CUPS_CSPACE_SRGB;
  unsigned char *line = malloc(h.cupsBytesPerLine);
  if (!line)
    return 1;
  for (int page = 1; page <= pages; page++) {
    if (!cupsRasterWriteHeader2(ras, &h))
      return 1;
    for (int row = 0; row < v[1]; row++) {
      memset(line, 0xff, h.cupsBytesPerLine);
      int y = row - Y;
      if (y >= 0 && y < H && !(kind == BLANK2 && page == 2))
        for (int x = 0; x < W; x++) {
          uint32_t c = turn ? pixel(kind, H - 1 - y, x, H, W, s, page)
                            : pixel(kind, x, y, W, H, s, page);
          unsigned char *o = line + 3 * (size_t)(x + X);
          o[0] = (unsigned char)(c >> 16);
          o[1] = (unsigned char)(c >> 8);
          o[2] = (unsigned char)c;
        }
      if (cupsRasterWritePixels(ras, line, h.cupsBytesPerLine) != h.cupsBytesPerLine)
        return 1;
    }
  }
  free(line);
  cupsRasterClose(ras);
  return close(fd) == 0 ? 0 : 1;
}
