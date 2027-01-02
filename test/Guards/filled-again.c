// RFC 0043 amendment 169: an owner that gave its block up is null when a
// function is given its address to fill it again, whatever the function does
// with what it finds there.
// RUN: %weavec_cc -O2 -fweavec-safe -c %s -o %t.o
// RUN: %weavec_cc -O2 -DLIBRARY -c %s -o %t.lib.o
// RUN: %weavec_cc %t.o %t.lib.o -o %t && %t | FileCheck %s
// RUN: %weavec_cc -O1 -fweavec-safe -fweavec-safe-checks=full -c %s -o %t.full.o
// RUN: %weavec_cc %t.full.o %t.lib.o -o %t.full && %t.full | FileCheck %s
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct item {
  int n;
};
struct shelf {
  struct item *WEAVEC_OWNED top;
  int left;
};

// Gives the next item, in place of the one it finds.
int next_item(int *left, struct item *WEAVEC_OWNED_IF(return == 0) *out);

#ifdef LIBRARY
int next_item(int *left, struct item **out) {
  if (*left == 0)
    return -1;
  if (*out != NULL)
    printf("found %d\n", (*out)->n);
  free(*out);
  *out = malloc(sizeof **out);
  if (*out == NULL)
    return -1;
  (*out)->n = (*left)--;
  return 0;
}
#else
static int drain(int left) {
  int sum = 0;
  struct item *item;
  while (next_item(&left, &item) == 0) {
    sum += item->n;
    free(item);
  }
  return sum;
}

static int refill(struct shelf *s) {
  free(s->top);
  if (next_item(&s->left, &s->top) != 0)
    return -1;
  return s->top->n;
}

__attribute__((noinline)) static int again(struct item *WEAVEC_OWNED *at) {
  int left = 9;
  free(*at);
  return next_item(&left, at);
}

static int fetch(int depth, int *left) {
  struct item *item;
  int rc = depth < 2 ? next_item(left, &item) : -1;
  if (rc != 0)
    return rc;
  const int n = item->n;
  free(item);
  return n;
}

int main(void) {
  // CHECK: 6
  printf("%d\n", drain(3));
  struct shelf s = {.top = NULL, .left = 2};
  // CHECK-NEXT: 2
  printf("%d\n", refill(&s));
  // CHECK-NEXT: 1
  printf("%d\n", refill(&s));
  // CHECK-NEXT: -1
  printf("%d\n", refill(&s));
  // CHECK-NEXT: 0 9
  const int rc = again(&s.top);
  printf("%d %d\n", rc, s.top == NULL ? -1 : s.top->n);
  free(s.top);
  int left = 5;
  // CHECK-NEXT: 5 -1
  const int first = fetch(1, &left);
  printf("%d %d\n", first, fetch(2, &left));
  return 0;
}
#endif
