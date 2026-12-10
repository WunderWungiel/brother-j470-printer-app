// SPDX-License-Identifier: GPL-3.0-or-later
// Page writers: PNM, PNG, JPEG. Each writes <path>.part and renames it into
// place, so a failed page never leaves a file. libpng and libjpeg report
// errors by longjmp; each setjmp covers only libpng/libjpeg calls in the same
// frame, so no longjmp crosses brj_scan_page_rows.
#define _POSIX_C_SOURCE 200809L
#include "scan_out.h"

#include <errno.h>
#include <math.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <jpeglib.h>
#include <png.h>

bool brj_out_format_from_path(const char *path, brj_out_format_t *out) {
  const char *slash = strrchr(path, '/');
  const char *base = slash ? slash + 1 : path;
  const char *dot = strrchr(base, '.');
  if (!dot || dot == base)
    return false;
  static const struct {
    const char *ext;
    brj_out_format_t f;
  } t[] = {{".pnm", BRJ_OUT_PNM}, {".ppm", BRJ_OUT_PNM}, {".pgm", BRJ_OUT_PNM},
           {".pbm", BRJ_OUT_PNM}, {".png", BRJ_OUT_PNG}, {".jpg", BRJ_OUT_JPEG},
           {".jpeg", BRJ_OUT_JPEG}};
  for (size_t i = 0; i < sizeof t / sizeof t[0]; i++)
    if (strcasecmp(dot, t[i].ext) == 0) {
      *out = t[i].f;
      return true;
    }
  return false;
}

// --- PNM ---

static bool pnm_row(void *ctx, const uint8_t *row) {
  const size_t *rb = ((void **)ctx)[1];
  return fwrite(row, 1, *rb, ((void **)ctx)[0]) == *rb;
}

static bool write_pnm(const brj_scan_page_t *pg, FILE *f, char *err, size_t errlen) {
  int magic = pg->mode == BRJ_SCAN_COLOR ? 6 : pg->mode == BRJ_SCAN_GRAY ? 5 : 4;
  if (fprintf(f, "P%d\n%u %u\n%s", magic, pg->width, pg->height, magic == 4 ? "" : "255\n") < 0)
    return false;
  size_t rb = pg->row_bytes;
  void *ctx[2] = {f, &rb};
  return brj_scan_page_rows(pg, pnm_row, ctx, err, errlen);
}

// --- PNG ---

typedef struct {
  png_structp ps;
  png_infop pi;
  FILE *f;
  bool io_error, png_error;
  bool invert;
  uint8_t *tmp; // line-art row, inverted
  size_t row_bytes;
  char msg[128];
} png_ctx_t;

static void png_write_cb(png_structp ps, png_bytep data, size_t n) {
  png_ctx_t *c = png_get_io_ptr(ps);
  if (!c->io_error && fwrite(data, 1, n, c->f) != n)
    c->io_error = true;
}

static void png_flush_cb(png_structp ps) { (void)ps; }

static void png_err_cb(png_structp ps, png_const_charp msg) {
  png_ctx_t *c = png_get_error_ptr(ps);
  snprintf(c->msg, sizeof c->msg, "%s", msg);
  png_longjmp(ps, 1);
}

static void png_warn_cb(png_structp ps, png_const_charp msg) {
  (void)ps;
  (void)msg;
}

static bool png_row(void *ctx, const uint8_t *row) {
  png_ctx_t *c = ctx;
  const uint8_t *out = row;
  if (c->invert) {
    for (size_t i = 0; i < c->row_bytes; i++)
      c->tmp[i] = (uint8_t)~row[i];
    out = c->tmp;
  }
  if (setjmp(png_jmpbuf(c->ps))) {
    c->png_error = true;
    return false;
  }
  png_write_row(c->ps, out);
  return !c->io_error;
}

static bool write_png(const brj_scan_page_t *pg, FILE *f, char *err, size_t errlen) {
  png_ctx_t c = {.f = f, .invert = pg->mode == BRJ_SCAN_LINEART, .row_bytes = pg->row_bytes};
  c.ps = png_create_write_struct(PNG_LIBPNG_VER_STRING, &c, png_err_cb, png_warn_cb);
  if (!c.ps || !(c.pi = png_create_info_struct(c.ps)) ||
      (c.invert && !(c.tmp = malloc(pg->row_bytes)))) {
    png_destroy_write_struct(&c.ps, c.pi ? &c.pi : NULL);
    snprintf(err, errlen, "out of memory");
    return false;
  }
  bool ok = false;
  if (setjmp(png_jmpbuf(c.ps))) {
    snprintf(err, errlen, "PNG: %s", c.msg);
    goto done;
  }
  png_set_write_fn(c.ps, &c, png_write_cb, png_flush_cb);
  int depth = pg->mode == BRJ_SCAN_LINEART ? 1 : 8;
  int ctype = pg->mode == BRJ_SCAN_COLOR ? PNG_COLOR_TYPE_RGB : PNG_COLOR_TYPE_GRAY;
  png_set_IHDR(c.ps, c.pi, pg->width, pg->height, depth, ctype, PNG_INTERLACE_NONE,
               PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
  png_uint_32 ppm = (png_uint_32)lround(pg->dpi / 0.0254);
  png_set_pHYs(c.ps, c.pi, ppm, ppm, PNG_RESOLUTION_METER);
  png_write_info(c.ps, c.pi);
  if (!brj_scan_page_rows(pg, png_row, &c, err, errlen)) {
    if (c.png_error)
      snprintf(err, errlen, "PNG: %s", c.msg);
    goto done;
  }
  if (setjmp(png_jmpbuf(c.ps))) {
    snprintf(err, errlen, "PNG: %s", c.msg);
    goto done;
  }
  png_write_end(c.ps, NULL);
  ok = !c.io_error;
done:
  png_destroy_write_struct(&c.ps, &c.pi);
  free(c.tmp);
  return ok;
}

// --- JPEG ---

typedef struct {
  struct jpeg_error_mgr pub;
  jmp_buf jb;
} jout_err_t;

typedef struct {
  struct jpeg_compress_struct ci;
  jout_err_t e;
  bool failed;
} jpeg_ctx_t;

static void jout_exit(j_common_ptr ci) { longjmp(((jout_err_t *)ci->err)->jb, 1); }

static void jout_emit(j_common_ptr ci, int level) {
  (void)ci;
  (void)level;
}

static bool jpeg_row(void *ctx, const uint8_t *row) {
  jpeg_ctx_t *c = ctx;
  if (setjmp(c->e.jb)) {
    c->failed = true;
    return false;
  }
  JSAMPROW rp = (JSAMPROW)row;
  jpeg_write_scanlines(&c->ci, &rp, 1);
  return true;
}

static void jpeg_msg(jpeg_ctx_t *c, char *err, size_t errlen) {
  char msg[JMSG_LENGTH_MAX];
  c->e.pub.format_message((j_common_ptr)&c->ci, msg);
  snprintf(err, errlen, "JPEG: %s", msg);
}

static bool encode_jpeg(const brj_scan_page_t *pg, FILE *f, char *err, size_t errlen) {
  jpeg_ctx_t c = {0};
  c.ci.err = jpeg_std_error(&c.e.pub);
  c.e.pub.error_exit = jout_exit;
  c.e.pub.emit_message = jout_emit;
  jpeg_create_compress(&c.ci);
  bool ok = false;
  if (setjmp(c.e.jb)) {
    jpeg_msg(&c, err, errlen);
    goto done;
  }
  jpeg_stdio_dest(&c.ci, f);
  c.ci.image_width = pg->width;
  c.ci.image_height = pg->height;
  bool colour = pg->mode == BRJ_SCAN_COLOR;
  c.ci.input_components = colour ? 3 : 1;
  c.ci.in_color_space = colour ? JCS_RGB : JCS_GRAYSCALE;
  jpeg_set_defaults(&c.ci);
  jpeg_set_quality(&c.ci, 90, TRUE);
  c.ci.density_unit = 1; // dots per inch
  c.ci.X_density = c.ci.Y_density = (UINT16)pg->dpi;
  jpeg_start_compress(&c.ci, TRUE);
  if (!brj_scan_page_rows(pg, jpeg_row, &c, err, errlen)) {
    if (c.failed)
      jpeg_msg(&c, err, errlen);
    goto done;
  }
  if (setjmp(c.e.jb)) {
    jpeg_msg(&c, err, errlen);
    goto done;
  }
  jpeg_finish_compress(&c.ci);
  ok = true;
done:
  jpeg_destroy_compress(&c.ci);
  return ok;
}

static bool write_jpeg(const brj_scan_page_t *pg, FILE *f, char *err, size_t errlen) {
  if (pg->mode == BRJ_SCAN_COLOR && pg->jpeg_intact)
    return fwrite(pg->jpeg, 1, pg->jpeg_len, f) == pg->jpeg_len;
  return encode_jpeg(pg, f, err, errlen);
}

// --- the atomic file ---

bool brj_scan_page_write(const brj_scan_page_t *pg, brj_out_format_t fmt, const char *path,
                         char *err, size_t errlen) {
  if (errlen)
    err[0] = '\0';
  if (fmt == BRJ_OUT_JPEG && pg->mode == BRJ_SCAN_LINEART) {
    snprintf(err, errlen, "line-art can't be saved as JPEG; use .png or .pnm");
    return false;
  }
  if (pg->height == 0 || pg->width == 0) {
    snprintf(err, errlen, "page %u has no rows", pg->number);
    return false;
  }
  size_t n = strlen(path) + sizeof ".part";
  char *part = malloc(n);
  if (!part) {
    snprintf(err, errlen, "out of memory");
    return false;
  }
  snprintf(part, n, "%s.part", path);
  FILE *f = fopen(part, "wb");
  if (!f) {
    snprintf(err, errlen, "%s: %s", part, strerror(errno));
    free(part);
    return false;
  }
  bool ok;
  switch (fmt) {
  case BRJ_OUT_PNM: ok = write_pnm(pg, f, err, errlen); break;
  case BRJ_OUT_PNG: ok = write_png(pg, f, err, errlen); break;
  default: ok = write_jpeg(pg, f, err, errlen); break;
  }
  int e = errno;
  if (fflush(f) != 0 || ferror(f)) {
    e = errno;
    ok = false;
  }
  if (fclose(f) != 0 && ok) {
    e = errno;
    ok = false;
  }
  if (ok && rename(part, path) != 0) {
    e = errno;
    snprintf(err, errlen, "%s: %s", path, strerror(e));
    ok = false;
  }
  if (!ok) {
    if (!err[0])
      snprintf(err, errlen, "%s: %s", part, strerror(e));
    unlink(part);
  }
  free(part);
  return ok;
}
