// Columns of numbers and of texts, with filters, groups and a join.
// RUN: %convert %s
#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum type { T_INT, T_REAL, T_TEXT };

struct column {
  char *name;
  enum type type;
  size_t count, cap;
  union {
    long *ints;
    double *reals;
    char **texts;
  } u;
};

struct frame {
  struct column *columns;
  size_t ncolumns;
  size_t nrows;
};

static void *grow(void *old, size_t *cap, size_t size) {
  size_t next = *cap ? *cap * 2 : 8;
  void *p = realloc(old, next * size);
  if (!p)
    abort();
  *cap = next;
  return p;
}

static char *dup_range(const char *from, size_t n) {
  char *s = malloc(n + 1);
  if (!s)
    abort();
  memcpy(s, from, n);
  s[n] = '\0';
  return s;
}

static void column_init(struct column *c, const char *name, enum type type) {
  memset(c, 0, sizeof *c);
  c->name = dup_range(name, strlen(name));
  c->type = type;
}

static void column_free(struct column *c) {
  free(c->name);
  switch (c->type) {
  case T_INT:
    free(c->u.ints);
    break;
  case T_REAL:
    free(c->u.reals);
    break;
  case T_TEXT:
    for (size_t i = 0; i < c->count; i++)
      free(c->u.texts[i]);
    free(c->u.texts);
    break;
  }
}

static void push_int(struct column *c, long v) {
  if (c->count == c->cap)
    c->u.ints = grow(c->u.ints, &c->cap, sizeof(long));
  c->u.ints[c->count++] = v;
}
static void push_real(struct column *c, double v) {
  if (c->count == c->cap)
    c->u.reals = grow(c->u.reals, &c->cap, sizeof(double));
  c->u.reals[c->count++] = v;
}
static void push_text(struct column *c, const char *s, size_t n) {
  if (c->count == c->cap)
    c->u.texts = grow(c->u.texts, &c->cap, sizeof(char *));
  c->u.texts[c->count++] = dup_range(s, n);
}

static void frame_free(struct frame *f) {
  for (size_t i = 0; i < f->ncolumns; i++)
    column_free(&f->columns[i]);
  free(f->columns);
  memset(f, 0, sizeof *f);
}

static struct column *frame_add(struct frame *f, const char *name,
                                enum type type) {
  struct column *bigger =
      realloc(f->columns, (f->ncolumns + 1) * sizeof *bigger);
  if (!bigger)
    abort();
  f->columns = bigger;
  struct column *c = &f->columns[f->ncolumns++];
  column_init(c, name, type);
  return c;
}

static struct column *frame_find(struct frame *f, const char *name) {
  for (size_t i = 0; i < f->ncolumns; i++)
    if (!strcmp(f->columns[i].name, name))
      return &f->columns[i];
  return NULL;
}

static enum type guess(const char *s, size_t n) {
  enum type t = T_INT;
  for (size_t i = 0; i < n; i++) {
    if (isdigit((unsigned char)s[i]) || (i == 0 && s[i] == '-'))
      continue;
    if (s[i] == '.' && t == T_INT) {
      t = T_REAL;
      continue;
    }
    return T_TEXT;
  }
  return n ? t : T_TEXT;
}

static const char *field_end(const char *p) {
  while (*p && *p != ',' && *p != '\n')
    p++;
  return p;
}

static bool frame_read(struct frame *f, const char *csv) {
  memset(f, 0, sizeof *f);
  const char *p = csv;
  const char *second = strchr(csv, '\n');
  if (!second)
    return false;
  second++;
  for (;;) { // names, with the types of the first row
    const char *e = field_end(p);
    const char *v = field_end(second);
    char *name = dup_range(p, (size_t)(e - p));
    frame_add(f, name, guess(second, (size_t)(v - second)));
    free(name);
    second = *v == ',' ? v + 1 : v;
    p = e + 1;
    if (*e != ',')
      break;
  }
  while (*p) {
    for (size_t i = 0; i < f->ncolumns; i++) {
      const char *e = field_end(p);
      struct column *c = &f->columns[i];
      if (c->type == T_INT)
        push_int(c, strtol(p, NULL, 10));
      else if (c->type == T_REAL)
        push_real(c, strtod(p, NULL));
      else
        push_text(c, p, (size_t)(e - p));
      p = *e ? e + 1 : e;
      if (*e != ',' && i + 1 < f->ncolumns) {
        frame_free(f);
        return false;
      }
    }
    f->nrows++;
  }
  return true;
}

static void copy_cell(struct column *to, const struct column *from,
                      size_t row) {
  switch (from->type) {
  case T_INT:
    push_int(to, from->u.ints[row]);
    break;
  case T_REAL:
    push_real(to, from->u.reals[row]);
    break;
  case T_TEXT:
    push_text(to, from->u.texts[row], strlen(from->u.texts[row]));
    break;
  }
}

typedef bool (*predicate)(const struct frame *f, size_t row, void *context);

static struct frame frame_filter(const struct frame *f, predicate keep,
                                 void *context) {
  struct frame out = {0};
  for (size_t i = 0; i < f->ncolumns; i++)
    frame_add(&out, f->columns[i].name, f->columns[i].type);
  for (size_t row = 0; row < f->nrows; row++) {
    if (!keep(f, row, context))
      continue;
    for (size_t i = 0; i < f->ncolumns; i++)
      copy_cell(&out.columns[i], &f->columns[i], row);
    out.nrows++;
  }
  return out;
}

static double cell_real(const struct column *c, size_t row) {
  return c->type == T_INT    ? (double)c->u.ints[row]
         : c->type == T_REAL ? c->u.reals[row]
                             : 0;
}

struct group {
  const char *key;
  double sum;
  size_t n;
};

static int by_key(const void *a, const void *b) {
  const struct group *x = a, *y = b;
  return strcmp(x->key, y->key);
}

static struct frame frame_group(struct frame *f, const char *key,
                                const char *value) {
  struct frame out = {0};
  const struct column *k = frame_find(f, key), *v = frame_find(f, value);
  if (!k || !v || k->type != T_TEXT)
    return out;
  struct group *groups = NULL;
  size_t n = 0, cap = 0;
  for (size_t row = 0; row < f->nrows; row++) {
    size_t at = 0;
    while (at < n && strcmp(groups[at].key, k->u.texts[row]))
      at++;
    if (at == n) {
      if (n == cap)
        groups = grow(groups, &cap, sizeof *groups);
      groups[n++] = (struct group){.key = k->u.texts[row]};
    }
    groups[at].sum += cell_real(v, row);
    groups[at].n++;
  }
  if (n)
    qsort(groups, n, sizeof *groups, by_key);
  frame_add(&out, key, T_TEXT);
  frame_add(&out, "mean", T_REAL);
  for (size_t i = 0; i < n; i++) {
    push_text(&out.columns[0], groups[i].key, strlen(groups[i].key));
    push_real(&out.columns[1], groups[i].sum / (double)groups[i].n);
    out.nrows++;
  }
  free(groups);
  return out;
}

static struct frame frame_join(struct frame *a, struct frame *b,
                               const char *on) {
  struct frame out = {0};
  const struct column *ka = frame_find(a, on), *kb = frame_find(b, on);
  if (!ka || !kb || ka->type != T_TEXT || kb->type != T_TEXT)
    return out;
  for (size_t i = 0; i < a->ncolumns; i++)
    frame_add(&out, a->columns[i].name, a->columns[i].type);
  for (size_t i = 0; i < b->ncolumns; i++)
    if (&b->columns[i] != kb)
      frame_add(&out, b->columns[i].name, b->columns[i].type);
  for (size_t x = 0; x < a->nrows; x++)
    for (size_t y = 0; y < b->nrows; y++) {
      if (strcmp(ka->u.texts[x], kb->u.texts[y]))
        continue;
      size_t to = 0;
      for (size_t i = 0; i < a->ncolumns; i++)
        copy_cell(&out.columns[to++], &a->columns[i], x);
      for (size_t i = 0; i < b->ncolumns; i++)
        if (&b->columns[i] != kb)
          copy_cell(&out.columns[to++], &b->columns[i], y);
      out.nrows++;
    }
  return out;
}

static void frame_print(const struct frame *f) {
  for (size_t i = 0; i < f->ncolumns; i++)
    printf("%s%s", i ? " | " : "", f->columns[i].name);
  printf("\n");
  for (size_t row = 0; row < f->nrows; row++) {
    for (size_t i = 0; i < f->ncolumns; i++) {
      const struct column *c = &f->columns[i];
      if (i)
        printf(" | ");
      if (c->type == T_INT)
        printf("%ld", c->u.ints[row]);
      else if (c->type == T_REAL)
        printf("%.2f", c->u.reals[row]);
      else
        printf("%s", c->u.texts[row]);
    }
    printf("\n");
  }
}

struct above {
  const char *column;
  double limit;
};
static bool is_above(const struct frame *f, size_t row, void *context) {
  const struct above *a = context;
  for (size_t i = 0; i < f->ncolumns; i++)
    if (!strcmp(f->columns[i].name, a->column))
      return cell_real(&f->columns[i], row) > a->limit;
  return false;
}

int main(void) {
  struct frame people, cities;
  if (!frame_read(&people,
                  "name,age,city,score\nann,31,oslo,2.5\nbob,25,rome,1.5\n"
                  "cid,47,oslo,4.0\ndee,38,paris,3.25\neve,19,rome,0.5\n"))
    return 1;
  if (!frame_read(&cities,
                  "city,country\noslo,norway\nrome,italy\nparis,france\n")) {
    frame_free(&people);
    return 1;
  }
  struct above a = {"age", 24};
  struct frame adults = frame_filter(&people, is_above, &a);
  frame_print(&adults);
  struct frame means = frame_group(&adults, "city", "score");
  frame_print(&means);
  struct frame joined = frame_join(&means, &cities, "city");
  frame_print(&joined);
  struct frame bad;
  printf("%d\n", frame_read(&bad, "a,b,c\n1,2\n"));
  frame_free(&joined);
  frame_free(&means);
  frame_free(&adults);
  frame_free(&cities);
  frame_free(&people);
  return 0;
}
