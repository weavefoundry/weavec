// RFC 0062 §5: a place that gave its block up holds the pointer until it is
// assigned: a function that is called in between, and reaches the place another
// way, finds null there, or the block zeroed.
// RUN: %weavec_cc -O0 -fweavec-safe -fweavec-safe-checks=bounds %s -o %t && %t | FileCheck %s
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t && %t | FileCheck %s
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>
WEAVEC_SAFE_FILE;

struct user {
  int id;
  int admin;
};
struct table {
  struct user *WEAVEC_OWNED current;
};
struct ctx {
  struct table *t;
};
#define OUT_OF_LINE __attribute__((noinline))

OUT_OF_LINE static struct user *WEAVEC_OWNED make(int id, int admin) {
  struct user *u = calloc(1, sizeof *u);
  if (!u)
    abort();
  u->id = id;
  u->admin = admin;
  return u;
}
OUT_OF_LINE static void login(struct table *t, int id, int admin) {
  free(t->current);
  t->current = NULL;
  t->current = make(id, admin);
}
OUT_OF_LINE static void print(const char *what, const struct user *u) {
  printf("%s: %d %d\n", what, u->id, u->admin);
}

struct list {
  size_t n;
  struct user *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) items;
};
struct room {
  struct list *l;
};

// Another block is made of the same type, and the place is read.
OUT_OF_LINE static int look(const char *what, const struct ctx *c) {
  struct user *n = make(9, 1);
  const struct user *u = c->t->current;
  printf("%s: %d\n", what, u ? u->admin : 0);
  free(n);
  return 0;
}
OUT_OF_LINE static void released(struct table *t, const struct ctx *c) {
  free(t->current);
  // CHECK: released: 0
  look("released", c);
  t->current = make(1, 0);
}
// Given up through the local that borrowed it.
OUT_OF_LINE static void through_local(struct table *t, const struct ctx *c) {
  struct user *u = t->current;
  free(u);
  // CHECK: local: 0
  look("local", c);
  t->current = make(1, 0);
}
// By one of two statements.
OUT_OF_LINE static void drop(struct user *WEAVEC_OWNED u) { free(u); }
OUT_OF_LINE static void either(struct table *t, const struct ctx *c, int how) {
  if (how)
    free(t->current);
  else
    drop(t->current);
  // CHECK: either: 0
  // CHECK: either: 0
  look("either", c);
  t->current = make(1, 0);
}
// By a function that goes on while its caller's place holds the pointer.
OUT_OF_LINE static void finish(struct user *WEAVEC_OWNED u,
                               const struct ctx *c) {
  free(u);
  // CHECK: finish: 0
  look("finish", c);
}
OUT_OF_LINE static void in_callee(struct table *t, const struct ctx *c) {
  finish(t->current, c);
  t->current = make(1, 0);
}
// In the value that the place is assigned.
OUT_OF_LINE static struct user *WEAVEC_OWNED remake(const struct ctx *c) {
  // CHECK: value: 0
  look("value", c);
  return make(1, 0);
}
OUT_OF_LINE static void in_value(struct table *t, const struct ctx *c) {
  free(t->current);
  t->current = remake(c);
}
// Read by a path of the function itself.
OUT_OF_LINE static void itself(struct table *t, const struct ctx *c) {
  free(t->current);
  struct user *n = make(9, 1);
  const struct user *u = c->t->current;
  // CHECK: itself: 0
  printf("itself: %d\n", u ? u->admin : 0);
  free(n);
  t->current = make(1, 0);
}
// Elements, while the rest are released.
OUT_OF_LINE static void close(struct user *WEAVEC_OWNED u,
                              const struct room *r) {
  int admin = 0;
  struct user *n = make(9, 1);
  if (r->l->items[0])
    admin = r->l->items[0]->admin;
  free(n);
  free(u);
  printf("element: %d\n", admin);
}
OUT_OF_LINE static void elements(struct list *WEAVEC_OWNED l,
                                 const struct room *r) {
  // CHECK: element: 0
  // CHECK: element: 0
  for (size_t i = 0; i < l->n; i++) {
    close(l->items[i], r);
    l->items[i] = NULL;
  }
  free(l->items);
  free(l);
}
int main(void) {
  struct table t = {.current = make(1, 0)};
  struct ctx c = {.t = &t};
  released(&t, &c);
  through_local(&t, &c);
  either(&t, &c, 0);
  either(&t, &c, 1);
  in_callee(&t, &c);
  in_value(&t, &c);
  itself(&t, &c);
  free(t.current);

  struct list *l = calloc(1, sizeof *l);
  if (!l)
    abort();
  l->items = calloc(2, sizeof *l->items);
  if (!l->items)
    abort();
  l->n = 2;
  l->items[0] = make(1, 0);
  l->items[1] = make(2, 0);
  struct room r = {.l = l};
  elements(l, &r);
  return 0;
}
