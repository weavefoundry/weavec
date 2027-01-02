// RUN: %weavec_cc -std=gnu17 -g -O2 -fweavec-safe %s -o %t && %t | FileCheck %s
// RUN: %weavec_cc -std=gnu17 -g -O0 -fweavec-safe %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: not --crash %t push 2>&1 | FileCheck --check-prefix=PUSH %s
// RUN: not --crash %t.o0 push 2>&1 | FileCheck --check-prefix=PUSH %s
// RUN: not --crash %t drop 2>&1 | FileCheck --check-prefix=DROP %s
// RUN: not --crash %t.o0 drop 2>&1 | FileCheck --check-prefix=DROP %s
//
// RFC 0043, amendment 352: a node that the function was given, or made in place
// of it. That it is on its own is compared when the program runs.

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct conn {
  int id;
  bool broken;
  struct conn *WEAVEC_OWNED next;
};
struct pool {
  struct conn *WEAVEC_OWNED head;
  int made;
};

static struct conn *WEAVEC_OWNED open1(struct pool *p) {
  struct conn *c = calloc(1, sizeof *c);
  if (!c)
    abort();
  c->id = ++p->made;
  return c;
}

void put(struct pool *p, struct conn *WEAVEC_OWNED c) {
  if (c->broken) {
    free(c);
    c = open1(p);
  }
  // PUSH: weavec: owner-leak at {{.*}}given-or-made.c:[[@LINE+1]]
  c->next = p->head;
  p->head = c;
}

int drop(struct pool *p, struct conn *WEAVEC_OWNED c, bool again) {
  if (again) {
    free(c);
    c = open1(p);
  }
  int id = c->id;
  // DROP: weavec: owner-leak at {{.*}}given-or-made.c:[[@LINE+1]]
  free(c);
  return id;
}

// (The rules would say so where `put` is called.)
WEAVEC_UNSAFE int main(int argc, char **argv) {
  struct pool p = {0};
  struct conn *c = open1(&p);
  if (argc > 1) {
    c->next = open1(&p);
    if (strcmp(argv[1], "push") == 0)
      put(&p, c);
    else
      return drop(&p, c, false);
    return 0;
  }
  put(&p, c);
  c = open1(&p);
  c->broken = true;
  put(&p, c);
  for (struct conn *each = p.head; each; each = each->next)
    printf("%d ", each->id);
  printf("%d ", drop(&p, open1(&p), false));
  printf("%d\n", drop(&p, open1(&p), true));
  // CHECK: 3 1 4 6
  while (p.head) {
    struct conn *first = p.head;
    p.head = first->next;
    free(first);
  }
  return 0;
}
