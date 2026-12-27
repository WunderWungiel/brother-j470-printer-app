// SPDX-License-Identifier: GPL-3.0-or-later
// Compares two MFC-J470DW print streams (docs/protocol/hbp.md §4).
//
// usage: cmp [--flip] WIN OURS
//
// Prints one JSON object for the job and one per page both jobs have.
// --flip changes one dot of OURS in memory, as a negative control.
// Exit 2: a stream is malformed. Differences do not change the exit status.
//
// Dots are compared slot by slot when both pages have the same passes, else
// by paper position; rows landing on the same position are never merged.
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { MAX_ROW = 8192, MAX_FIELDS = 32, PITCH = 80 };

typedef struct {
  char name[8];
  size_t at, len; // value bytes in the file
} field_t;

// One command of a page body other than G and Z.
typedef struct {
  uint8_t c;
  unsigned v, slot; // slot: rows sent so far in the current pass
} cmd_t;

typedef struct {
  size_t at; // payload offset; 0 for Z
  unsigned len;
} row_t;

typedef struct {
  unsigned pos, slots;
  int d; // direction byte, -1 without
  size_t first; // index of its first row
} pass_t;

typedef struct {
  field_t f[MAX_FIELDS];
  size_t nf, padding;
  size_t user_at, user_len; // the 4Y field, whole
  unsigned planes, bits, width, feed;
  cmd_t *cmds;
  row_t *rows;
  pass_t *passes;
  size_t ncmds, nrows, npasses, cap_cmds, cap_rows, cap_passes;
} page_t;

typedef struct {
  const char *path;
  uint8_t *d;
  size_t n, p;
  bool jpeg;
  page_t *pages;
  size_t npages, cap_pages;
} job_t;

static _Noreturn void die(const job_t *j, const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  fprintf(stderr, "%s: byte %zu: ", j->path, j->p);
  vfprintf(stderr, fmt, ap);
  fputc('\n', stderr);
  va_end(ap);
  exit(2);
}

static void *grow(void *a, size_t *cap, size_t need, size_t size) {
  if (need <= *cap)
    return a;
  *cap = *cap ? *cap * 2 : 64;
  a = realloc(a, *cap * size);
  if (!a) {
    fputs("out of memory\n", stderr);
    exit(1);
  }
  return a;
}

// ---- parsing ------------------------------------------------------------------

static const uint8_t *need(job_t *j, size_t n) {
  if (j->n - j->p < n)
    die(j, "truncated");
  return j->d + j->p;
}

static unsigned u16(const uint8_t *b) { return (unsigned)b[0] | (unsigned)b[1] << 8; }

static bool at(const job_t *j, const char *s, size_t n) {
  return j->n - j->p >= n && memcmp(j->d + j->p, s, n) == 0;
}

static void esc_bar(job_t *j) {
  const uint8_t *b = need(j, 5);
  if (b[0] != 0x1b || b[1] != '|' || b[2] != (j->jpeg ? 2 : 1) || b[3] || b[4] != 0x0c)
    die(j, "expected ESC |");
  j->p += 5;
}

static size_t nuls(job_t *j) {
  size_t from = j->p;
  while (j->p < j->n && !j->d[j->p])
    j->p++;
  return j->p - from;
}

static void field(job_t *j, page_t *g, const char *name, size_t skip, size_t len) {
  if (g->nf == MAX_FIELDS)
    die(j, "too many header fields");
  need(j, skip + len);
  field_t *f = &g->f[g->nf++];
  snprintf(f->name, sizeof f->name, "%s", name);
  f->at = j->p + skip;
  f->len = len;
  j->p += skip + len;
}

static void header(job_t *j, page_t *g) {
  char name[8];
  for (;;) {
    const uint8_t *b = need(j, 1);
    if (*b == 'X') {
      j->p++;
      break;
    }
    need(j, 3);
    if (b[0] == '4' && b[1] == 'Y') {
      if (g->user_len)
        die(j, "second 4Y");
      const uint8_t *end = memchr(b + 2, 0, j->n - j->p - 2);
      if (!end)
        die(j, "unterminated 4Y");
      g->user_at = j->p;
      g->user_len = (size_t)(end + 1 - b);
      j->p += g->user_len;
    } else if (b[0] == '2' && (b[1] == 'S' || b[1] == 'R')) {
      field(j, g, b[1] == 'S' ? "2S" : "2R", 2, 1);
    } else if (b[0] == 'U' && b[1] == 'S') {
      need(j, 4);
      field(j, g, "US", 4, u16(b + 2));
    } else if (b[0] == 'N') {
      snprintf(name, sizeof name, "N%u", b[1]);
      field(j, g, name, 2, 1);
    } else if (b[0] == 's') {
      field(j, g, "s", 1, b[1] == 0xff ? 3 : 1);
    } else {
      static const struct {
        char c;
        uint8_t len;
      } simple[] = {{'R', 2}, {'I', 1}, {'M', 1}, {'D', 1}, {'P', 3}, {'T', 1},
                    {'S', 8}, {'y', 1}, {'Y', 2}, {'q', 2}, {'p', 4}, {'h', 1}};
      size_t k = 0;
      while (k < sizeof simple / sizeof *simple && simple[k].c != (char)b[0])
        k++;
      if (k == sizeof simple / sizeof *simple)
        die(j, "unknown header byte 0x%02x", b[0]);
      snprintf(name, sizeof name, "%c", b[0]);
      field(j, g, name, 1, simple[k].len);
    }
  }
  const field_t *mode = NULL;
  for (size_t i = 0; i < g->nf; i++)
    if (strcmp(g->f[i].name, "I") == 0)
      mode = &g->f[i];
  if (!mode)
    die(j, "header without I");
  uint8_t v = j->d[mode->at];
  g->planes = v & 1 ? 4 : 1;
  g->bits = (v & 0xf0) == 0x30 ? 2 : 4;
  g->padding = nuls(j);
}

// Decodes a G payload into out (MAX_ROW bytes); returns its width.
static unsigned unpack(job_t *j, const row_t *r, uint8_t *out) {
  size_t p = r->at, end = p + r->len, w = 0;
  while (p < end) {
    unsigned zeros = j->d[p] & 31, lit = j->d[p] >> 5;
    p++;
    if (lit > end - p)
      die(j, "literal overruns its row");
    if (w + zeros + lit > MAX_ROW)
      die(j, "row too wide");
    memset(out + w, 0, zeros);
    memcpy(out + w + zeros, j->d + p, lit);
    w += zeros + lit;
    p += lit;
  }
  return (unsigned)w;
}

static void add_row(job_t *j, page_t *g, size_t payload, unsigned len) {
  static uint8_t scratch[MAX_ROW];
  if (!g->npasses)
    die(j, "row before the first pass");
  g->rows = grow(g->rows, &g->cap_rows, g->nrows + 1, sizeof *g->rows);
  row_t *r = &g->rows[g->nrows++];
  *r = (row_t){payload, len};
  if (payload) {
    unsigned w = unpack(j, r, scratch);
    if (!g->width)
      g->width = w;
    if (!w || w != g->width)
      die(j, "row of %u bytes on a page of %u", w, g->width);
  }
  g->passes[g->npasses - 1].slots++;
}

static void body_dots(job_t *j, page_t *g) {
  int d = -1;
  for (;;) {
    const uint8_t *b = need(j, 1);
    if (*b == 'G') {
      need(j, 3);
      unsigned len = u16(b + 1);
      if (!len)
        die(j, "empty row");
      need(j, 3 + (size_t)len);
      add_row(j, g, j->p + 3, len);
      j->p += 3 + (size_t)len;
      continue;
    }
    if (*b == 'Z') {
      add_row(j, g, 0, 0);
      j->p++;
      continue;
    }
    cmd_t c = {*b, 0, g->npasses ? g->passes[g->npasses - 1].slots : 0};
    if (*b == 0x1b)
      break; // the last copy ends without a form feed
    switch (*b) {
    case 'F':
      c.v = u16(need(j, 3) + 1);
      g->feed += c.v;
      j->p += 3;
      break;
    case 'T':
      c.v = u16(need(j, 3) + 1);
      j->p += 3;
      break;
    case 'D':
    case 'I':
      c.v = need(j, 2)[1];
      if (*b == 'D')
        d = (int)c.v;
      j->p += 2;
      break;
    case 'i':
      if (need(j, 2)[1] != 'v')
        die(j, "i without v");
      g->passes = grow(g->passes, &g->cap_passes, g->npasses + 1, sizeof *g->passes);
      g->passes[g->npasses++] = (pass_t){g->feed, 0, d, g->nrows};
      d = -1;
      j->p += 2;
      break;
    case 't':
    case 0x0c:
      j->p++;
      break;
    default:
      die(j, "unknown command 0x%02x", *b);
    }
    g->cmds = grow(g->cmds, &g->cap_cmds, g->ncmds + 1, sizeof *g->cmds);
    g->cmds[g->ncmds++] = c;
    if (c.c == 0x0c)
      break;
  }
  if (d >= 0)
    die(j, "direction without a pass");
  for (size_t i = 0; i < g->npasses; i++)
    if (!g->passes[i].slots || g->passes[i].slots % g->planes)
      die(j, "pass %zu has %u rows", i + 1, g->passes[i].slots);
}

static void body_jpeg(job_t *j, page_t *g) {
  for (;;) {
    const uint8_t *b = need(j, 4);
    if (b[0] != 'G')
      die(j, "expected a JPEG block");
    unsigned len = u16(b + 1);
    if (!len && b[3] == 0xff) {
      j->p += 4;
      break;
    }
    if (!len || b[3])
      die(j, "bad JPEG block");
    need(j, 4 + (size_t)len);
    g->rows = grow(g->rows, &g->cap_rows, g->nrows + 1, sizeof *g->rows);
    g->rows[g->nrows++] = (row_t){j->p + 4, len};
    j->p += 4 + (size_t)len;
  }
  if (!g->nrows)
    die(j, "page without a JPEG");
  if (at(j, "\x0c", 1)) {
    g->cmds = grow(g->cmds, &g->cap_cmds, 1, sizeof *g->cmds);
    g->cmds[g->ncmds++] = (cmd_t){0x0c, 0, 0};
    j->p++;
  }
}

static void load(job_t *j, const char *path) {
  *j = (job_t){.path = path};
  FILE *f = fopen(path, "rb");
  long n = -1;
  if (f && fseek(f, 0, SEEK_END) == 0)
    n = ftell(f);
  if (n < 0 || !(j->d = malloc((size_t)n + 1))) {
    perror(path);
    exit(1);
  }
  rewind(f);
  j->n = (size_t)n;
  if (fread(j->d, 1, j->n, f) != j->n) {
    perror(path);
    exit(1);
  }
  fclose(f);

  if (nuls(j) != 4608)
    die(j, "expected 4608 NULs");
  j->jpeg = need(j, 5)[2] == 2;
  esc_bar(j);
  if (!at(j, "\x1b@", 2))
    die(j, "expected ESC @");
  j->p += 2;
  do {
    esc_bar(j);
    j->pages = grow(j->pages, &j->cap_pages, j->npages + 1, sizeof *j->pages);
    page_t *g = &j->pages[j->npages++];
    memset(g, 0, sizeof *g);
    header(j, g);
    if (j->jpeg)
      body_jpeg(j, g);
    else
      body_dots(j, g);
  } while (!at(j, "\x1b@", 2));
  j->p += 2;
  if (j->p != j->n)
    die(j, "data after the job");
}

// ---- comparing ------------------------------------------------------------------

static const char *truth(bool v) { return v ? "true" : "false"; }

// The job without its 4Y fields.
static uint8_t *without_user(const job_t *j, size_t *n) {
  uint8_t *out = malloc(j->n + 1);
  if (!out)
    exit(1);
  size_t from = 0;
  *n = 0;
  for (size_t i = 0; i <= j->npages; i++) {
    size_t to = j->n, next = j->n;
    if (i < j->npages) {
      if (!j->pages[i].user_len)
        continue;
      to = j->pages[i].user_at;
      next = to + j->pages[i].user_len;
    }
    memcpy(out + *n, j->d + from, to - from);
    *n += to - from;
    from = next;
  }
  return out;
}

static const field_t *find(const page_t *g, const char *name) {
  for (size_t i = 0; i < g->nf; i++)
    if (strcmp(g->f[i].name, name) == 0)
      return &g->f[i];
  return NULL;
}

static void hex(const job_t *j, const field_t *f) {
  if (!f) {
    fputs("null", stdout);
    return;
  }
  putchar('"');
  for (size_t i = 0; i < f->len; i++)
    printf("%02x", j->d[f->at + i]);
  putchar('"');
}

static void print_header(const job_t *a, const page_t *g, const job_t *b, const page_t *h) {
  const char *sep = "";
  fputs("\"header\": {", stdout);
  for (int side = 0; side < 2; side++) {
    const page_t *from = side ? h : g;
    for (size_t i = 0; i < from->nf; i++) {
      const char *name = from->f[i].name;
      const field_t *x = find(g, name), *y = find(h, name);
      if (side ? x != NULL
               : y && x->len == y->len && !memcmp(a->d + x->at, b->d + y->at, x->len))
        continue;
      printf("%s\"%s\": [", sep, name);
      hex(a, x);
      fputs(", ", stdout);
      hex(b, y);
      putchar(']');
      sep = ", ";
    }
  }
  if (g->padding != h->padding)
    printf("%s\"padding\": [\"%zu\", \"%zu\"]", sep, g->padding, h->padding);
  putchar('}');
}

// An inked row on the paper.
typedef struct {
  unsigned plane, y;
  size_t order, row;
} place_t;

static int by_place(const void *a, const void *b) {
  const place_t *p = a, *q = b;
  if (p->plane != q->plane)
    return p->plane < q->plane ? -1 : 1;
  if (p->y != q->y)
    return p->y < q->y ? -1 : 1;
  return p->order < q->order ? -1 : p->order > q->order;
}

// Every row of g that is not blank, by plane, position and pass.
static place_t *places(job_t *j, const page_t *g, size_t *n) {
  static uint8_t buf[MAX_ROW];
  place_t *out = malloc((g->nrows + 1) * sizeof *out);
  if (!out)
    exit(1);
  *n = 0;
  for (size_t i = 0; i < g->npasses; i++)
    for (unsigned s = 0; s < g->passes[i].slots; s++) {
      size_t r = g->passes[i].first + s;
      if (!g->rows[r].at)
        continue;
      unsigned w = unpack(j, &g->rows[r], buf), k = 0;
      while (k < w && !buf[k])
        k++;
      if (k < w)
        out[(*n)++] = (place_t){g->planes == 1 ? 3 : s % 4,
                                g->passes[i].pos + PITCH * (s / g->planes), r, r};
    }
  qsort(out, *n, sizeof *out, by_place);
  return out;
}

typedef struct {
  unsigned long win, ours, differ;
  long first_y, first_x; // -1: equal
} ink_t;

static void compare_rows(const page_t *g, const uint8_t *a, const page_t *h,
                         const uint8_t *b, unsigned y, ink_t *k) {
  unsigned width = g->width > h->width ? g->width : h->width;
  unsigned mask = (1u << g->bits) - 1;
  for (unsigned i = 0; i < width; i++) {
    if (!a[i] && !b[i])
      continue;
    for (unsigned s = 8; s > 0; s -= g->bits) {
      unsigned v = a[i] >> (s - g->bits) & mask, w = b[i] >> (s - g->bits) & mask;
      k->win += v != 0;
      k->ours += w != 0;
      if (v == w)
        continue;
      if (!k->differ++) {
        k->first_y = y;
        k->first_x = (long)(i * 8 / g->bits + (8 - s) / g->bits);
      }
    }
  }
}

static bool same_passes(const page_t *g, const page_t *h) {
  if (g->npasses != h->npasses || g->planes != h->planes)
    return false;
  for (size_t i = 0; i < g->npasses; i++)
    if (g->passes[i].pos != h->passes[i].pos || g->passes[i].slots != h->passes[i].slots)
      return false;
  return true;
}

static void compare_dots(job_t *a, const page_t *g, job_t *b, const page_t *h, bool *flip) {
  static const char inks[] = "CMYK";
  static uint8_t x[MAX_ROW], y[MAX_ROW];
  bool passes = same_passes(g, h), d = g->npasses == h->npasses, rows = passes,
       cmds = g->ncmds == h->ncmds;
  for (size_t i = 0; d && i < g->npasses; i++)
    d = g->passes[i].d == h->passes[i].d;
  for (size_t i = 0; cmds && i < g->ncmds; i++)
    cmds = g->cmds[i].c == h->cmds[i].c && g->cmds[i].v == h->cmds[i].v &&
           g->cmds[i].slot == h->cmds[i].slot;
  for (size_t i = 0; rows && i < g->nrows; i++) {
    const row_t *r = &g->rows[i], *s = &h->rows[i];
    rows = !r->at == !s->at && r->len == s->len &&
           !memcmp(a->d + r->at, b->d + s->at, r->len);
  }

  ink_t ink[4];
  for (int i = 0; i < 4; i++)
    ink[i] = (ink_t){0, 0, 0, -1, -1};
  size_t n, m, i = 0, k = 0;
  place_t *p = places(a, g, &n), *q = places(b, h, &m);
  bool comparable = g->bits == h->bits;
  while (comparable && (i < n || k < m)) {
    int c = i == n ? 1 : k == m ? -1 : 0;
    if (!c) {
      place_t u = p[i], v = q[k];
      if (!passes)
        u.order = v.order = 0; // the j-th row here against the j-th row there
      c = by_place(&u, &v);
    }
    const place_t *here = c <= 0 ? &p[i] : &q[k];
    memset(x, 0, sizeof x);
    memset(y, 0, sizeof y);
    if (c <= 0)
      unpack(a, &g->rows[p[i++].row], x);
    if (c >= 0) {
      unpack(b, &h->rows[q[k++].row], y);
      for (size_t z = 0; *flip && z < h->width; z++)
        if (y[z]) {
          // The lowest dot of the first inked byte.
          y[z] ^= 1;
          *flip = false;
        }
    }
    compare_rows(g, x, h, y, here->y, &ink[here->plane]);
  }
  printf(", \"passes_equal\": %s, \"d_equal\": %s, \"commands_equal\": %s, "
         "\"rows_equal\": %s, \"passes\": [%zu, %zu], \"total\": [%u, %u], "
         "\"width\": [%u, %u], \"bits\": [%u, %u], \"blank\": [%s, %s], \"inks\": {",
         truth(passes), truth(d), truth(cmds), truth(rows), g->npasses, h->npasses,
         g->feed, h->feed, g->width, h->width, g->bits, h->bits, truth(!n), truth(!m));
  const char *sep = "";
  for (int c = 0; comparable && c < 4; c++) {
    if (g->planes == 1 && h->planes == 1 && c < 3)
      continue;
    printf("%s\"%c\": {\"win\": %lu, \"ours\": %lu, \"differ\": %lu", sep, inks[c],
           ink[c].win, ink[c].ours, ink[c].differ);
    if (ink[c].differ)
      printf(", \"first\": [%ld, %ld]", ink[c].first_y, ink[c].first_x);
    putchar('}');
    sep = ", ";
  }
  if (!comparable)
    printf("\"all\": {\"win\": %zu, \"ours\": %zu, \"differ\": %zu}", n, m, n + m);
  putchar('}');
  free(p);
  free(q);
}

static size_t payload(const job_t *j, const page_t *g, uint8_t **out) {
  size_t n = 0;
  *out = malloc(j->n);
  if (!*out)
    exit(1);
  for (size_t i = 0; i < g->nrows; i++) {
    memcpy(*out + n, j->d + g->rows[i].at, g->rows[i].len);
    n += g->rows[i].len;
  }
  return n;
}

static void compare_jpeg(const job_t *a, const page_t *g, const job_t *b, const page_t *h) {
  uint8_t *x, *y;
  size_t n = payload(a, g, &x), m = payload(b, h, &y);
  bool blocks = g->nrows == h->nrows;
  for (size_t i = 0; blocks && i < g->nrows; i++)
    blocks = g->rows[i].len == h->rows[i].len;
  printf(", \"payload_equal\": %s, \"blocks_equal\": %s, \"commands_equal\": %s, "
         "\"payload\": [%zu, %zu]",
         truth(n == m && !memcmp(x, y, n)), truth(blocks), truth(g->ncmds == h->ncmds), n, m);
  free(x);
  free(y);
}

int main(int argc, char **argv) {
  bool flip = argc > 1 && strcmp(argv[1], "--flip") == 0;
  if (argc != 3 + flip) {
    fputs("usage: cmp [--flip] WIN OURS\n", stderr);
    return 1;
  }
  job_t a, b;
  load(&a, argv[1 + flip]);
  load(&b, argv[2 + flip]);

  size_t n, first = 0;
  uint8_t *win = without_user(&a, &n);
  bool user = false;
  for (size_t i = 0; i < b.npages; i++)
    user |= b.pages[i].user_len > 0;
  while (first < a.n && first < b.n && a.d[first] == b.d[first])
    first++;
  bool equal = a.n == b.n && first == a.n;
  printf("{\"pages\": [%zu, %zu], \"family\": [\"%s\", \"%s\"], \"equal\": %s, "
         "\"equal_except_4y\": %s, \"ours_has_4y\": %s, \"first_difference\": ",
         a.npages, b.npages, a.jpeg ? "jpeg" : "dots", b.jpeg ? "jpeg" : "dots",
         truth(equal), truth(!user && n == b.n && !memcmp(win, b.d, n)), truth(user));
  if (equal)
    puts("null}");
  else
    printf("%zu}\n", first);
  free(win);
  if (a.jpeg != b.jpeg)
    return 0;

  for (size_t i = 0; i < a.npages && i < b.npages; i++) {
    const page_t *g = &a.pages[i], *h = &b.pages[i];
    printf("{\"page\": %zu, ", i + 1);
    print_header(&a, g, &b, h);
    if (a.jpeg)
      compare_jpeg(&a, g, &b, h);
    else
      compare_dots(&a, g, &b, h, &flip);
    puts("}");
  }
  return 0;
}
