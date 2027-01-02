// RFC 0043, amendment 301: a function of the file is given the new last
// element of an array before its owners are named.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// expected-no-diagnostics
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
struct col {
  char *WEAVEC_OWNED name;
  int t;
};
struct fr {
  struct col *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) cols;
  size_t n;
};
struct fc {
  struct col *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) cols;
  size_t n, cap;
};
static void init(struct col *c, const char *name) {
  memset(c, 0, sizeof *c);
  c->name = strdup(name);
}
static void init2(struct col *c, const char *name) {
  c->name = strdup(name);
  c->t = 1;
}
struct col *a1(struct fr *f, const char *name) {
  struct col *b = realloc(f->cols, (f->n + 1) * sizeof *b);
  if (!b)
    abort();
  f->cols = b;
  f->n++;
  struct col *c = &f->cols[f->n - 1];
  init(c, name);
  return c;
}
struct col *a2(struct fc *f, const char *name) {
  if (f->n == f->cap)
    return NULL;
  struct col *c = &f->cols[f->n++];
  init(c, name);
  return c;
}
struct col *a3(struct fc *f, const char *name) {
  if (f->n == f->cap)
    return NULL;
  struct col *c = &f->cols[f->n++];
  c->name = strdup(name);
  return c;
}
struct col *a4(struct fc *f, const char *name) {
  if (f->n == f->cap)
    return NULL;
  init2(&f->cols[f->n++], name);
  return &f->cols[f->n - 1];
}
void a5(struct fc *f, const char *name) {
  if (f->n == f->cap)
    return;
  f->cols[f->n++] = (struct col){.name = strdup(name)};
}
void a6(struct fc *f, const char *name) {
  if (f->n == f->cap)
    return;
  f->cols[f->n++].name = strdup(name);
}
void a7(struct fc *f, const char *name) {
  if (f->n == f->cap)
    return;
  struct col *c = &f->cols[f->n++];
  *c = (struct col){.name = strdup(name)};
}
void a8(struct fc *f, const char *name) {
  if (f->n == f->cap)
    return;
  struct col *c = &f->cols[f->n++];
  memset(c, 0, sizeof *c);
  c->name = strdup(name);
}
void b1(struct fc *f, const char *name) {
  for (size_t i = 0; i < f->n; i++)
    init(&f->cols[i], name);
}
