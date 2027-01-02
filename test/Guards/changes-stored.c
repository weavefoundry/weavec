// RFC 0062 amendment 2: a local gave its block to an owner that is reached
// through a reference, or to a function, and is used again: what the function
// then releases may be above it. It reads its own block, zeroed (0), and never
// the one that was made since (7).
// RUN: %weavec_cc -O0 -fweavec-safe -fweavec-safe-checks=bounds %s -o %t
// RUN: %t | FileCheck %s
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t
// RUN: %t | FileCheck %s
// RUN: %weavec_cc -O2 -fweavec-safe -fsyntax-only %s
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct node {
  struct node *WEAVEC_OWNED next;
  struct node *prev;
  double value;
};
#define OUT __attribute__((noinline))
OUT static void nodes_free(struct node *WEAVEC_OWNED n) {
  while (n) {
    struct node *next = n->next;
    n->next = NULL;
    free(n);
    n = next;
  }
}
OUT static struct node *WEAVEC_OWNED node_new(double value) {
  struct node *n = calloc(1, sizeof *n);
  if (!n)
    abort();
  n->value = value;
  return n;
}
OUT static void suffix(struct node *WEAVEC_ESCAPES last,
                       struct node *WEAVEC_OWNED n) {
  last->next = n;
}
// What `n` reads after the list it is in ended, and another node was made.
static double after(const struct node *n) {
  struct node *other = node_new(7);
  const double value = n->value;
  nodes_free(other);
  return value;
}
OUT static double stored(struct node *WEAVEC_OWNED list) {
  struct node *n = node_new(5);
  struct node *last = list->prev;
  last->next = n;
  nodes_free(list);
  return after(n);
}
OUT static double copied(struct node *WEAVEC_OWNED list) {
  struct node *n = node_new(5);
  const struct node *same = n;
  struct node *last = list->prev;
  last->next = n;
  nodes_free(list);
  return after(same);
}
OUT static double inside(struct node *WEAVEC_OWNED list) {
  struct node *n = node_new(5);
  const double *value = &n->value;
  struct node *last = list->prev;
  last->next = n;
  nodes_free(list);
  struct node *other = node_new(7);
  const double found = *value;
  nodes_free(other);
  return found;
}
OUT static double given(struct node *WEAVEC_OWNED list) {
  struct node *n = node_new(5);
  struct node *last = list->prev;
  suffix(last, n);
  nodes_free(list);
  return after(n);
}
static struct node *WEAVEC_OWNED one(void) {
  struct node *n = node_new(1);
  n->prev = n;
  return n;
}
int main(void) {
  // CHECK: stored 0
  printf("stored %g\n", stored(one()));
  // CHECK: copied 0
  printf("copied %g\n", copied(one()));
  // CHECK: inside 0
  printf("inside %g\n", inside(one()));
  // CHECK: given 0
  printf("given %g\n", given(one()));
}
