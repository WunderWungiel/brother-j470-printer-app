// SPDX-License-Identifier: GPL-3.0-or-later
// pngraw FILE: write a PNG as binary PNM (P4, P5 or P6), samples unchanged.
#include <png.h>
#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv) {
  FILE *f = argc == 2 ? fopen(argv[1], "rb") : NULL;
  png_structp ps = png_create_read_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
  png_infop pi = ps ? png_create_info_struct(ps) : NULL;
  if (!f || !pi || setjmp(png_jmpbuf(ps)))
    return 1;
  png_init_io(ps, f);
  png_read_info(ps, pi);
  int depth = png_get_bit_depth(ps, pi), type = png_get_color_type(ps, pi);
  unsigned w = png_get_image_width(ps, pi), h = png_get_image_height(ps, pi);
  int kind = type == PNG_COLOR_TYPE_RGB && depth == 8 ? 6
             : type == PNG_COLOR_TYPE_GRAY && depth == 8 ? 5
             : type == PNG_COLOR_TYPE_GRAY && depth == 1 ? 4 : 0;
  if (!kind || png_get_interlace_type(ps, pi) != PNG_INTERLACE_NONE)
    return 1;
  if (kind == 4)
    png_set_invert_mono(ps); // PBM: 1 is black
  size_t n = png_get_rowbytes(ps, pi);
  png_bytep row = malloc(n);
  if (!row)
    return 1;
  printf("P%d\n%u %u\n%s", kind, w, h, kind == 4 ? "" : "255\n");
  for (unsigned y = 0; y < h; y++) {
    png_read_row(ps, row, NULL);
    if (kind == 4 && w % 8)
      row[n - 1] &= (png_byte)(0xff00 >> (w % 8));
    fwrite(row, 1, n, stdout);
  }
  free(row);
  png_destroy_read_struct(&ps, &pi, NULL);
  fclose(f);
  return fflush(stdout) || ferror(stdout);
}
