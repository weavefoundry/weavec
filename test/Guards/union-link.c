// RFC 0043, amendment 361: a node is released whose 'next' is not known, and
// whose other link, in a tagged union, was: the program asks.
// RUN: rm -f %t && %weavec_cc -O2 -g -fweavec-safe %s -o %t
// RUN: %t | FileCheck %s --check-prefix=FINE
// RUN: not --crash %t 1 2>&1 | FileCheck %s
// FINE: released
// CHECK: weavec: owner-leak at {{.*}}union-link.c:[[#FREE:]]:{{.*}}'t' is released while 't->next' owns a block
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
struct type {
  struct type *WEAVEC_OWNED next;
  enum { NAMED, LIST } kind;
  union {
    struct type *WEAVEC_OWNED item WEAVEC_WHEN(LIST);
    int id WEAVEC_WHEN(NAMED);
  } WEAVEC_TAGGED_BY(kind);
};
struct field {
  struct field *WEAVEC_OWNED next;
  struct type *WEAVEC_OWNED of;
};
struct module {
  struct type *WEAVEC_OWNED types;
  struct field *WEAVEC_OWNED fields;
};
static struct type *WEAVEC_OWNED make(int id, struct type *WEAVEC_OWNED item) {
  struct type *t = calloc(1, sizeof *t);
  if (!t)
    abort();
  if (item) {
    t->kind = LIST;
    t->item = item;
  } else {
    t->id = id;
  }
  return t;
}
static void type_free(struct type *WEAVEC_OWNED t) {
  if (!t)
    return;
  if (t->kind == LIST)
    type_free(t->item);
  free(t);
}
static void clear(struct module *m) {
  while (m->types) {
    struct type *t = m->types;
    m->types = t->next;
    type_free(t);
  }
  while (m->fields) {
    struct field *f = m->fields;
    m->fields = f->next;
    type_free(f->of);
    free(f);
  }
}
static void add(struct module *m, struct type *WEAVEC_OWNED t) {
  t->next = m->types;
  m->types = t;
}
int main(int argc, char **argv) {
  struct module m = {0};
  add(&m, make(1, NULL));
  add(&m, make(0, make(0, make(2, NULL))));
  struct field *f = calloc(1, sizeof *f);
  if (!f)
    abort();
  f->next = m.fields;
  m.fields = f;
  f->of = make(0, make(3, NULL));
  if (argc > 1)
    f->of->next = make(4, NULL);
  clear(&m);
  puts("released");
  return 0;
}
