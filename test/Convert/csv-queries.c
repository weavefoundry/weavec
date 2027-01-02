// Tables read from CSV: rows of owned strings that are sorted, filtered and
// grouped.
// RUN: %convert %s
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct cell {
  int is_num;
  double num;
  char *str;
};

struct column {
  char *name;
  struct cell *cells;
};

struct table {
  struct column *cols;
  size_t ncols;
  size_t nrows, caprows;
};

static void *xrealloc(void *p, size_t n) {
  void *q = realloc(p, n);
  if (!q) {
    perror("realloc");
    exit(1);
  }
  return q;
}

static char *field(const char **pp) {
  const char *p = *pp;
  size_t len = 0, cap = 16;
  char *out = xrealloc(NULL, cap);
  int quoted = 0;
  if (*p == '"') {
    quoted = 1;
    p++;
  }
  for (;; p++) {
    char c = *p;
    if (c == '\0')
      break;
    if (quoted && c == '"') {
      if (p[1] != '"') {
        p++;
        break;
      }
      p++;
    } else if (!quoted && (c == ',' || c == '\n')) {
      break;
    }
    if (len + 1 >= cap)
      out = xrealloc(out, cap *= 2);
    out[len++] = c;
  }
  out[len] = '\0';
  *pp = p;
  return out;
}

static struct table *table_new(void) {
  struct table *t = xrealloc(NULL, sizeof *t);
  memset(t, 0, sizeof *t);
  return t;
}

static void table_free(struct table *t) {
  if (!t)
    return;
  for (size_t c = 0; c < t->ncols; c++) {
    for (size_t r = 0; r < t->nrows; r++)
      free(t->cols[c].cells[r].str);
    free(t->cols[c].cells);
    free(t->cols[c].name);
  }
  free(t->cols);
  free(t);
}

static void add_column(struct table *t, char *name) {
  t->cols = xrealloc(t->cols, (t->ncols + 1) * sizeof *t->cols);
  t->cols[t->ncols].name = name;
  t->cols[t->ncols].cells = NULL;
  t->ncols++;
}

static size_t add_row(struct table *t) {
  if (t->nrows == t->caprows) {
    t->caprows = t->caprows ? t->caprows * 2 : 4;
    for (size_t c = 0; c < t->ncols; c++)
      t->cols[c].cells =
          xrealloc(t->cols[c].cells, t->caprows * sizeof(struct cell));
  }
  for (size_t c = 0; c < t->ncols; c++)
    t->cols[c].cells[t->nrows] = (struct cell){0};
  return t->nrows++;
}

static struct cell cell_parse(char *text) {
  struct cell out = {0, 0, NULL};
  char *end;
  double v = strtod(text, &end);
  if (end != text && *end == '\0') {
    out.is_num = 1;
    out.num = v;
    free(text);
  } else {
    out.str = text;
  }
  return out;
}

static struct table *table_parse(const char *p) {
  struct table *t = table_new();
  while (*p && *p != '\n') {
    add_column(t, field(&p));
    if (*p == ',')
      p++;
  }
  if (*p == '\n')
    p++;
  while (*p) {
    size_t r = add_row(t);
    size_t c = 0;
    while (*p && *p != '\n') {
      char *f = field(&p);
      if (c < t->ncols)
        t->cols[c++].cells[r] = cell_parse(f);
      else
        free(f);
      if (*p == ',')
        p++;
    }
    if (*p == '\n')
      p++;
  }
  return t;
}

static int find_col(const struct table *t, const char *name) {
  for (size_t c = 0; c < t->ncols; c++)
    if (!strcmp(t->cols[c].name, name))
      return (int)c;
  return -1;
}

static int cell_cmp(const struct cell *a, const struct cell *b) {
  if (a->is_num && b->is_num)
    return (a->num > b->num) - (a->num < b->num);
  if (a->is_num != b->is_num)
    return b->is_num - a->is_num;
  return strcmp(a->str ? a->str : "", b->str ? b->str : "");
}

static void swap_rows(struct table *t, size_t a, size_t b) {
  for (size_t c = 0; c < t->ncols; c++) {
    struct cell tmp = t->cols[c].cells[a];
    t->cols[c].cells[a] = t->cols[c].cells[b];
    t->cols[c].cells[b] = tmp;
  }
}

static void sort_by(struct table *t, int col) {
  for (size_t i = 1; i < t->nrows; i++)
    for (size_t j = i; j > 0 && cell_cmp(&t->cols[col].cells[j - 1],
                                         &t->cols[col].cells[j]) > 0;
         j--)
      swap_rows(t, j - 1, j);
}

static void filter_min(struct table *t, int col, double min) {
  size_t out = 0;
  for (size_t r = 0; r < t->nrows; r++) {
    if (t->cols[col].cells[r].is_num && t->cols[col].cells[r].num >= min) {
      if (out != r)
        swap_rows(t, out, r);
      out++;
    }
  }
  while (t->nrows > out) {
    t->nrows--;
    for (size_t c = 0; c < t->ncols; c++) {
      free(t->cols[c].cells[t->nrows].str);
      t->cols[c].cells[t->nrows].str = NULL;
    }
  }
}

static void print_table(const struct table *t) {
  for (size_t c = 0; c < t->ncols; c++)
    printf("%s%s", c ? "|" : "", t->cols[c].name);
  putchar('\n');
  for (size_t r = 0; r < t->nrows; r++) {
    for (size_t c = 0; c < t->ncols; c++) {
      const struct cell *x = &t->cols[c].cells[r];
      if (c)
        putchar('|');
      if (x->is_num)
        printf("%g", x->num);
      else
        printf("%s", x->str ? x->str : "");
    }
    putchar('\n');
  }
}

int main(void) {
  struct table *t = table_parse(
      "name,age,city\n\"Lee, A\",41,Oslo\nBo,7,Rome\n\"Q \"\"x\"\"\",30,Bonn\n"
      "Cy,55\nDee,n/a,Kyiv\n");
  print_table(t);
  int age = find_col(t, "age");
  if (age >= 0) {
    sort_by(t, age);
    print_table(t);
    filter_min(t, age, 30);
    print_table(t);
  }
  table_free(t);
  return 0;
}
