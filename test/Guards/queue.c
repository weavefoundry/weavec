// Every macro of <weavec/queue.h> does what the one of <sys/queue.h> does, and
// the lists own their nodes (RFC 0043, amendment 151).
// RUN: %weavec_cc -std=gnu11 -O0 -fweavec-safe %s -o %t && env WEAVEC_RT_LEAKS=1 %t | FileCheck %s
// RUN: %weavec_cc -std=gnu11 -O2 -fweavec-safe %s -o %t && env WEAVEC_RT_LEAKS=1 %t | FileCheck %s
// RUN: %weavec_cc -std=gnu11 -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t && %t | FileCheck %s
// RUN: %weavec_cc -std=gnu11 -O2 -fweavec-safe -fweavec-checks=verify %s -o %t && %t 2>&1 | FileCheck %s
// CHECK: 5 4 3 33 2 0 s
// CHECK-NEXT: 9 0 1 2 3 33 4 5 q
// CHECK-NEXT: 5 4 32 3 33 2 0 l
// CHECK-NEXT: 9 0 1 2 32 3 33 4 5 5 4 33 3 32 2 1 0 9 t
// CHECK-NEXT: 12 11 10 12 11 10 10 11 12
#include <stdio.h>
#include <stdlib.h>

#include <weavec/queue.h>
struct s {
  int id;
  SLIST_ENTRY(s) link;
};
SLIST_HEAD(sh, s);
struct q {
  int id;
  STAILQ_ENTRY(q) link;
};
STAILQ_HEAD(qh, q);
struct l {
  int id;
  LIST_ENTRY(l) link;
};
LIST_HEAD(lh, l);
struct t {
  int id;
  TAILQ_ENTRY(t) link;
};
TAILQ_HEAD(th, t);
#define NEW(T, v)                                                              \
  ({                                                                           \
    struct T *n_ = calloc(1, sizeof *n_);                                      \
    if (!n_)                                                                   \
      abort();                                                                 \
    n_->id = (v);                                                              \
    n_;                                                                        \
  })
static void slist(void) {
  struct sh h = SLIST_HEAD_INITIALIZER(h);
  SLIST_INIT(&h);
  for (int i = 0; i < 6; i++) {
    struct s *n = NEW(s, i);
    SLIST_INSERT_HEAD(&h, n, link);
  }
  struct s *n;
  SLIST_FOREACH(n, &h, link) if (n->id == 3) break;
  if (n) {
    struct s *m = NEW(s, 33);
    SLIST_INSERT_AFTER(n, m, link);
  }
  SLIST_FOREACH(n, &h, link) if (n->id == 1) break;
  if (n) {
    SLIST_REMOVE(&h, n, s, link);
    free(n);
  }
  SLIST_FOREACH(n, &h, link) printf("%d ", n->id);
  while (!SLIST_EMPTY(&h)) {
    n = SLIST_FIRST(&h);
    SLIST_REMOVE_HEAD(&h, link);
    free(n);
  }
  puts("s");
}
static void stailq(void) {
  struct qh h;
  struct qh o;
  STAILQ_INIT(&h);
  STAILQ_INIT(&o);
  for (int i = 0; i < 6; i++) {
    struct q *n = NEW(q, i);
    STAILQ_INSERT_TAIL(&h, n, link);
  }
  struct q *f = NEW(q, 9);
  STAILQ_INSERT_HEAD(&h, f, link);
  struct q *g = NEW(q, 8);
  STAILQ_INSERT_HEAD(&o, g, link);
  STAILQ_CONCAT(&h, &o);
  struct q *n;
  STAILQ_FOREACH(n, &h, link) if (n->id == 3) break;
  if (n) {
    struct q *m = NEW(q, 33);
    STAILQ_INSERT_AFTER(&h, n, m, link);
  }
  STAILQ_FOREACH(n, &h, link) if (n->id == 8) break;
  if (n) {
    STAILQ_REMOVE(&h, n, q, link);
    free(n);
  }
  STAILQ_FOREACH(n, &h, link) printf("%d ", n->id);
  while ((n = STAILQ_FIRST(&h)) != NULL) {
    STAILQ_REMOVE_HEAD(&h, link);
    free(n);
  }
  puts("q");
}
static void list(void) {
  struct lh h;
  LIST_INIT(&h);
  for (int i = 0; i < 6; i++) {
    struct l *n = NEW(l, i);
    LIST_INSERT_HEAD(&h, n, link);
  }
  struct l *n;
  LIST_FOREACH(n, &h, link) if (n->id == 3) break;
  if (n) {
    struct l *m = NEW(l, 33);
    LIST_INSERT_AFTER(n, m, link);
  }
  if (n) {
    struct l *m = NEW(l, 32);
    LIST_INSERT_BEFORE(n, m, link);
  }
  LIST_FOREACH(n, &h, link) if (n->id == 1) break;
  if (n) {
    LIST_REMOVE(n, link);
    free(n);
  }
  LIST_FOREACH(n, &h, link) printf("%d ", n->id);
  while ((n = LIST_FIRST(&h)) != NULL) {
    LIST_REMOVE(n, link);
    free(n);
  }
  puts("l");
}
static void one(struct th *WEAVEC_ESCAPES h) {
  struct t *g = NEW(t, 8);
  TAILQ_INSERT_HEAD(h, g, link);
}
static void tailq(void) {
  struct th h;
  struct th o;
  TAILQ_INIT(&h);
  TAILQ_INIT(&o);
  for (int i = 0; i < 6; i++) {
    struct t *n = NEW(t, i);
    TAILQ_INSERT_TAIL(&h, n, link);
  }
  struct t *f = NEW(t, 9);
  TAILQ_INSERT_HEAD(&h, f, link);
  one(&o);
  TAILQ_CONCAT(&h, &o, link);
  struct t *n;
  TAILQ_FOREACH(n, &h, link) if (n->id == 3) break;
  if (n) {
    struct t *m = NEW(t, 33);
    TAILQ_INSERT_AFTER(&h, n, m, link);
  }
  if (n) {
    struct t *m = NEW(t, 32);
    TAILQ_INSERT_BEFORE(n, m, link);
  }
  TAILQ_FOREACH(n, &h, link) if (n->id == 8) break;
  if (n) {
    TAILQ_REMOVE(&h, n, link);
    free(n);
  }
  TAILQ_FOREACH(n, &h, link) printf("%d ", n->id);
  TAILQ_FOREACH_REVERSE(n, &h, th, link) printf("%d ", n->id);
  while ((n = TAILQ_FIRST(&h)) != NULL) {
    TAILQ_REMOVE(&h, n, link);
    free(n);
  }
  puts("t");
}
static void lr(struct lh *h, int from, int to) {
  struct l *n;
  LIST_FOREACH(n, h, link) if (n->id == from) break;
  if (!n)
    return;
  struct l *w = calloc(1, sizeof *w);
  if (!w)
    abort();
  w->id = to;
  LIST_REPLACE(n, w, link);
  free(n);
}
static void tr(struct th *h, int from, int to) {
  struct t *n;
  TAILQ_FOREACH(n, h, link) if (n->id == from) break;
  if (!n)
    return;
  struct t *w = calloc(1, sizeof *w);
  if (!w)
    abort();
  w->id = to;
  TAILQ_REPLACE(h, n, w, link);
  free(n);
}
static void replaced(void) {
  struct lh a = LIST_HEAD_INITIALIZER(a);
  struct th b = TAILQ_HEAD_INITIALIZER(b);
  for (int i = 0; i < 3; i++) {
    struct l *x = calloc(1, sizeof *x);
    struct t *y = calloc(1, sizeof *y);
    if (!x || !y)
      abort();
    x->id = y->id = i;
    LIST_INSERT_HEAD(&a, x, link);
    TAILQ_INSERT_HEAD(&b, y, link);
  }
  for (int i = 0; i < 3; i++) {
    lr(&a, i, i + 10);
    tr(&b, i, i + 10);
  }
  struct l *x;
  struct t *y;
  LIST_FOREACH(x, &a, link) printf("%d ", x->id);
  TAILQ_FOREACH(y, &b, link) printf("%d ", y->id);
  TAILQ_FOREACH_REVERSE(y, &b, th, link) printf("%d ", y->id);
  puts("");
  while ((x = LIST_FIRST(&a))) {
    LIST_REMOVE(x, link);
    free(x);
  }
  while ((y = TAILQ_FIRST(&b))) {
    TAILQ_REMOVE(&b, y, link);
    free(y);
  }
}
int main(void) {
  slist();
  stailq();
  list();
  tailq();
  replaced();
}
