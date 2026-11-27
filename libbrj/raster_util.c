#include "raster_util.h"

#include <stddef.h>

void brj_rotate_page_180(unsigned char *page, unsigned width, unsigned height,
                         unsigned bytes_per_pixel) {
  // A 180-degree rotation of a packed page is a reversal of pixel order.
  size_t n = (size_t)width * height;
  if (!page || n < 2 || bytes_per_pixel == 0)
    return;
  unsigned char *a = page;
  unsigned char *b = page + (n - 1) * bytes_per_pixel;
  while (a < b) {
    for (unsigned k = 0; k < bytes_per_pixel; k++) {
      unsigned char t = a[k];
      a[k] = b[k];
      b[k] = t;
    }
    a += bytes_per_pixel;
    b -= bytes_per_pixel;
  }
}
