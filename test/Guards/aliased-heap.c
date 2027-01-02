// RFC 0068, amendment 1: an interpreter's heap in one file, whose objects are
// owned by one list and referred to by all else.
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe %s -o %t
// RUN: %t | FileCheck %s
// RUN: %weavec_cc -std=gnu17 -O0 -fweavec-safe %s -o %t.0
// RUN: %t.0 | FileCheck %s
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe -fweavec-checks=verify %s -o %t.v
// RUN: %t.v 2>&1 | FileCheck %s
// CHECK: -190 23
// CHECK-NOT: weavec
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct WEAVEC_ALIASED obj {
  int kind;
  bool marked;
  struct obj *WEAVEC_OWNED next;
};
struct binding {
  struct obj obj;
  int name, value;
  struct binding *rest;
};
struct env {
  struct obj obj;
  struct binding *first;
  struct env *outer;
};
struct heap {
  struct obj *WEAVEC_OWNED objects;
  struct obj *roots[64];
  size_t top, count, limit;
};

static void mark(struct obj *o) {
  if (!o || o->marked)
    return;
  o->marked = true;
  if (o->kind == 1) {
    struct env *e = (struct env *)o;
    if (e->outer)
      mark(&e->outer->obj);
    for (struct binding *b = e->first; b; b = b->rest)
      mark(&b->obj);
  }
}

static void collect(struct heap *h) {
  for (size_t i = 0; i < h->top; i++)
    mark(h->roots[i]);
  struct obj *WEAVEC_OWNED *link = &h->objects;
  while (*link) {
    if ((*link)->marked) {
      (*link)->marked = false;
      link = &(*link)->next;
    } else {
      struct obj *WEAVEC_OWNED dead = *link;
      *link = dead->next;
      free(dead);
      h->count--;
    }
  }
}

static struct env *make_env(struct heap *h, struct env *WEAVEC_ESCAPES outer) {
  if (h->count >= h->limit)
    collect(h);
  struct env *WEAVEC_OWNED e = calloc(1, sizeof *e);
  if (!e)
    abort();
  e->obj.kind = 1;
  e->outer = outer;
  e->obj.next = h->objects;
  h->objects = &e->obj;
  h->count++;
  return e;
}

static void define(struct heap *h, struct env *WEAVEC_ESCAPES env, int name, int value) {
  if (h->count >= h->limit)
    collect(h);
  struct binding *WEAVEC_OWNED b = calloc(1, sizeof *b);
  if (!b)
    abort();
  b->obj.kind = 2;
  b->name = name;
  b->value = value;
  b->rest = env->first;
  env->first = b;
  b->obj.next = h->objects;
  h->objects = &b->obj;
  h->count++;
}

int main(void) {
  struct heap *WEAVEC_OWNED h = calloc(1, sizeof *h);
  if (!h)
    return 1;
  h->limit = 8;
  struct env *global = make_env(h, NULL);
  h->roots[h->top++] = &global->obj;
  for (int i = 0; i < 20; i++) {
    struct env *e = make_env(h, global);
    h->roots[h->top++] = &e->obj;
    define(h, e, i, i * i);
    define(h, global, i, -i);
    h->top--;
  }
  int n = 0;
  for (struct binding *b = global->first; b; b = b->rest)
    n += b->value;
  printf("%d %zu\n", n, h->count);
  while (h->objects) {
    struct obj *WEAVEC_OWNED o = h->objects;
    h->objects = o->next;
    free(o);
  }
  free(h);
  return 0;
}
