// RFC 0061 amendment 63: the call that makes a struct says its tag.
// RUN: rm -rf %t && mkdir -p %t && cp %s %t/value.c
// RUN: %weavec fix %t/value.c -- -std=gnu17 -w 2>&1 | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s < %t/value.c
// FIX: 4 errors before, 4 after
#include <stdlib.h>
enum kind { NUM, NAME, PAIR };
// 1: a constant of the tag's type, where the local is declared or assigned
// CHECK-LABEL: struct a {
// CHECK: number WEAVEC_WHEN(NUM);
// CHECK: name WEAVEC_WHEN(NAME);
// CHECK: } u WEAVEC_TAGGED_BY(kind);
struct a {
  enum kind kind;
  union {
    double number;
    const char *name;
  } u;
};
static struct a *make(int line, enum kind kind) {
  struct a *made = calloc(1, sizeof *made);
  if (!made || line < 0)
    abort();
  made->kind = kind;
  return made;
}
struct a *number(double v) {
  struct a *e = make(1, NUM);
  e->u.number = v;
  return e;
}
struct a *name(const char *text) {
  struct a *e;
  e = make(2, NAME);
  e->u.name = text;
  return e;
}
char first(const struct a *e) { return e->kind == NAME ? e->u.name[0] : '-'; }
// 2: two kinds, or one that is not a constant: only what else is known
// CHECK-LABEL: struct b {
// CHECK: {{^}}    double number;
// CHECK: at WEAVEC_WHEN(PAIR);
// CHECK: } u WEAVEC_TAGGED_BY(kind);
struct b {
  enum kind kind;
  union {
    double number;
    const int *at;
  } u;
};
static struct b filled(enum kind kind, enum kind other) {
  struct b made = {.kind = kind == other ? PAIR : kind};
  return made;
}
double twice(double v, enum kind kind) {
  struct b e = filled(NUM, NAME);
  e.u.number = v;
  struct b f = filled(kind, kind);
  f.u.number = v;
  return e.u.number + f.u.number;
}
int at(const struct b *e) { return e->kind == PAIR ? *e->u.at : 0; }
