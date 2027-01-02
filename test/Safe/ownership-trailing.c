// RFC 0043 amendment 126: a walker and the node it left, where the node is
// given to the second one before the loop and at the end of each turn. The one
// that the loop frees has the block; the walker only borrows it until it steps,
// and is null when the other is.
// RUN: %weavec_cc -fsyntax-only -fweavec-safe %s
// RUN: %weavec_cc -O1 -fweavec-safe %s -o %t && %t | FileCheck %s --check-prefix=RAN
// RUN: not %weavec_cc -fsyntax-only -fweavec-safe -DBAD -ferror-limit=0 -fno-caret-diagnostics %s 2>&1 | FileCheck %s --implicit-check-not=error:
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct node {
  struct node *WEAVEC_OWNED next;
  char *WEAVEC_OWNED text;
};
struct list {
  struct node *WEAVEC_OWNED head;
};
struct table {
  struct table *WEAVEC_OWNED next;
  struct node *WEAVEC_OWNED rows;
};

static struct node *WEAVEC_OWNED made(int count) {
  struct node *head = NULL;
  for (int i = 0; i < count; i++) {
    struct node *n = calloc(1, sizeof *n);
    if (!n)
      abort();
    n->text = malloc(8);
    n->next = head;
    head = n;
  }
  return head;
}

#ifndef BAD
// From a place that the list leaves after the loop, a parameter, a call.
static void clear(struct list *l) {
  struct node *p, *c;
  for (p = c = l->head; p; c = p) {
    p = p->next;
    free(c->text);
    free(c);
  }
  l->head = NULL;
}
static void drop(struct node *WEAVEC_OWNED head) {
  struct node *p, *c;
  for (c = p = head; c != NULL; c = p) {
    p = p->next;
    free(c->text);
    free(c);
  }
}
static void discard(void) {
  struct node *c = made(3);
  struct node *p = c;
  while (p) {
    p = c->next;
    free(c->text);
    free(c);
    c = p;
  }
}
static void nested(struct table *WEAVEC_OWNED all) {
  struct table *next, *t;
  struct node *p, *c;
  for (next = t = all; next != NULL; t = next) {
    next = next->next;
    for (p = c = t->rows; p != NULL; c = p) {
      p = p->next;
      free(c->text);
      free(c);
    }
    free(t);
  }
}
// One that only reads owns nothing.
static int count(const struct list *l) {
  int n = 0;
  const struct node *p, *c;
  for (p = c = l->head; p; c = p) {
    p = p->next;
    n += c->text != NULL;
  }
  return n;
}
int main(void) {
  struct list l = {made(4)};
  // RAN: 4 0
  printf("%d ", count(&l));
  clear(&l);
  printf("%d\n", count(&l));
  drop(made(2));
  discard();
  struct table *t = calloc(1, sizeof *t);
  if (!t)
    return 1;
  t->rows = made(2);
  nested(t);
  return 0;
}
#else
void stops(void) {
  struct node *p, *c;
  for (p = c = made(3); p; c = p) {
    p = p->next;
    free(c->text);
    free(c);
    if (p && p->text)
      break;
  }
// CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'p' goes out of scope while it may still own its block, when 'p->text' is not null [weavec-safe:owner-leak]
}
void twice(void) {
  struct node *p, *c;
  for (p = c = made(3); p; c = p) {
    p = p->next;
    free(c->text);
    free(c);
    // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'c' is used after it was released by 'free' [weavec-safe:owner-moved]
    free(c);
  }
}
void late(void) {
  struct node *p, *c;
  for (p = c = made(3); p; c = p) {
    // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'c' owns its block on some paths that lead here and only borrows one on others [weavec-safe:owner-moved]
    free(c->text);
    free(c);
    p = p->next;
  }
// CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'c' goes out of scope while it may still own its block [weavec-safe:owner-leak]
}
#endif
