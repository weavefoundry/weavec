// A small make: rules that own lists of names, and an order found in a graph.
// RUN: %convert %s
#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  char **data;
  size_t len, cap;
} strvec;

typedef struct target {
  char *name;
  strvec deps;
  strvec cmds;
  enum { FRESH, ACTIVE, DONE } state;
  long stamp;
  struct target *next; // in the bucket
} target;

#define NBUCKETS 31
typedef struct {
  target *buckets[NBUCKETS];
  target **order;
  size_t count, cap;
  long clock;
  int runs;
} makefile;

static char *dupn(const char *s, size_t n) {
  char *r = malloc(n + 1);
  if (!r)
    abort();
  memcpy(r, s, n);
  r[n] = '\0';
  return r;
}

static void sv_push(strvec *v, char *s) {
  if (v->len == v->cap) {
    size_t cap = v->cap ? v->cap * 2 : 4;
    char **data = realloc(v->data, cap * sizeof *data);
    if (!data)
      abort();
    v->data = data;
    v->cap = cap;
  }
  v->data[v->len++] = s;
}

static void sv_free(strvec *v) {
  for (size_t i = 0; i < v->len; i++)
    free(v->data[i]);
  free(v->data);
  v->data = NULL;
  v->len = v->cap = 0;
}

static unsigned hash(const char *s) {
  unsigned h = 5381;
  while (*s)
    h = h * 33 + (unsigned char)*s++;
  return h;
}

static target *lookup(makefile *m, const char *name, bool create) {
  target **slot = &m->buckets[hash(name) % NBUCKETS];
  for (target *t = *slot; t; t = t->next)
    if (strcmp(t->name, name) == 0)
      return t;
  if (!create)
    return NULL;
  target *t = calloc(1, sizeof *t);
  if (!t)
    abort();
  t->name = dupn(name, strlen(name));
  t->next = *slot;
  *slot = t;
  if (m->count == m->cap) {
    size_t cap = m->cap ? m->cap * 2 : 8;
    target **order = realloc(m->order, cap * sizeof *order);
    if (!order)
      abort();
    m->order = order;
    m->cap = cap;
  }
  m->order[m->count++] = t;
  return t;
}

static bool parse(makefile *m, const char *text) {
  target *current = NULL;
  int line = 1;
  while (*text) {
    size_t len = strcspn(text, "\n");
    if (text[0] == '\t') {
      if (!current) {
        fprintf(stderr, "line %d: command with no target\n", line);
        return false;
      }
      sv_push(&current->cmds, dupn(text + 1, len - 1));
    } else if (len > 0 && text[0] != '#') {
      const char *colon = memchr(text, ':', len);
      if (!colon) {
        fprintf(stderr, "line %d: missing ':'\n", line);
        return false;
      }
      char *name = dupn(text, (size_t)(colon - text));
      current = lookup(m, name, true);
      free(name);
      const char *p = colon + 1, *end = text + len;
      while (p < end) {
        while (p < end && isspace((unsigned char)*p))
          p++;
        const char *start = p;
        while (p < end && !isspace((unsigned char)*p))
          p++;
        if (p > start) {
          char *dep = dupn(start, (size_t)(p - start));
          lookup(m, dep, true);
          sv_push(&current->deps, dep);
        }
      }
    }
    text += len;
    if (*text == '\n')
      text++;
    line++;
  }
  return true;
}

static bool build(makefile *m, target *t) {
  if (t->state == DONE)
    return true;
  if (t->state == ACTIVE) {
    printf("cycle at %s\n", t->name);
    return false;
  }
  t->state = ACTIVE;
  long newest = 0;
  for (size_t i = 0; i < t->deps.len; i++) {
    target *d = lookup(m, t->deps.data[i], false);
    if (!d || !build(m, d))
      return false;
    if (d->stamp > newest)
      newest = d->stamp;
  }
  if (t->stamp <= newest) {
    for (size_t i = 0; i < t->cmds.len; i++) {
      printf("%s: %s\n", t->name, t->cmds.data[i]);
      m->runs++;
    }
    t->stamp = ++m->clock;
  }
  t->state = DONE;
  return true;
}

static void make_free(makefile *m) {
  for (size_t i = 0; i < NBUCKETS; i++) {
    target *t = m->buckets[i];
    while (t) {
      target *next = t->next;
      free(t->name);
      sv_free(&t->deps);
      sv_free(&t->cmds);
      free(t);
      t = next;
    }
    m->buckets[i] = NULL;
  }
  free(m->order);
  m->order = NULL;
  m->count = m->cap = 0;
}

int main(void) {
  makefile m = {0};
  m.clock = 10;
  if (!parse(&m, "# demo\nall: app docs\napp: main.o util.o\n\tcc -o app\n"
                 "main.o: main.c\n\tcc -c main.c\nutil.o: util.c util.h\n"
                 "\tcc -c util.c\ndocs: README\n\tmkdocs\n"))
    return 1;
  target *src = lookup(&m, "main.c", false);
  if (src)
    src->stamp = 5;
  target *all = lookup(&m, "all", false);
  bool ok = all && build(&m, all);
  printf("ok=%d runs=%d targets=%zu\n", ok, m.runs, m.count);
  for (size_t i = 0; i < m.count; i++)
    printf("%s@%ld ", m.order[i]->name, m.order[i]->stamp);
  putchar('\n');
  make_free(&m);
  makefile c = {0};
  if (parse(&c, "a: b\nb: c\nc: a\n")) {
    target *a = lookup(&c, "a", false);
    printf("cycle ok=%d\n", a ? build(&c, a) : -1);
  }
  make_free(&c);
  return 0;
}
