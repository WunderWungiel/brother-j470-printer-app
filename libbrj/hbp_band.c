// SPDX-License-Identifier: GPL-3.0-or-later
#include "hbp_band.h"

unsigned brj_band_height(unsigned lines) {
  unsigned n = 0, h = lines;
  for (;;) {
    n++;
    if (h < 500 && lines <= n * h)
      return h;
    h = (n + lines) / (n + 1) & ~7u;
  }
}
