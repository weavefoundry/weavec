// RFC 0043 amendment 49: `n->next = l->head;`, where the function was given
// `n` and has not looked at its link: the program stops with `owner-leak`
// when the link still owns a block, in both builds.
// RUN: %weavec_cc -O2 -fweavec-safe -DOTHER -c %s -o %t.o
// RUN: %weavec_cc -O2 -fweavec-safe %s %t.o -o %t.fast
// RUN: %weavec_cc -O0 -fweavec-safe %s %t.o -o %t.full
// RUN: %t.fast | FileCheck %s --check-prefix=OK
// RUN: %t.full | FileCheck %s --check-prefix=OK
// RUN: not --crash %t.fast chain 2>&1 | FileCheck %s --check-prefix=CHAIN
// RUN: not --crash %t.full chain 2>&1 | FileCheck %s --check-prefix=CHAIN
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct node {
  int value;
  struct node *WEAVEC_OWNED next;
};
struct list {
  struct node *WEAVEC_OWNED head;
};

// (What the caller knows would be an error: it is asked in another file.)
struct node *WEAVEC_OWNED take(struct list *l);

#ifdef OTHER
struct node *WEAVEC_OWNED take(struct list *l) {
  struct node *all = l->head;
  l->head = NULL;
  return all;
}
#else

__attribute__((noinline)) void push(struct list *l,
                                    struct node *WEAVEC_OWNED n) {
  // CHAIN: weavec: owner-leak at {{.*}}link-owner.c:[[@LINE+1]]:{{[0-9]+}}: 'n->next' is assigned over while it owns a block
  n->next = l->head;
  l->head = n;
}

static struct node *WEAVEC_OWNED make(int value) {
  struct node *n = calloc(1, sizeof *n);
  if (!n)
    abort();
  n->value = value;
  return n;
}

static void clear(struct list *l) {
  while (l->head) {
    struct node *n = l->head;
    l->head = n->next;
    free(n);
  }
}

int main(int argc, char **argv) {
  struct list l = {0};
  struct list other = {0};
  (void)argv;
  for (int i = 0; i < 3; i++) {
    struct node *n = make(i);
    push(&l, n);
    n->value += 10;
  }
  int sum = 0;
  for (const struct node *n = l.head; n; n = n->next)
    sum += n->value;
  printf("sum %d\n", sum); // OK: sum 33
  if (argc > 1) {
    // (The whole chain, not one node.)
    push(&other, take(&l));
  }
  clear(&l);
  clear(&other);
  return 0;
}
#endif
