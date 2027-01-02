// RFC 0055 amendment 17: a function of the program that returns what it
// allocates allocates for the type that its caller wants, in whichever file it
// is: a released block is used again at once, for an object of its type.
// RUN: %weavec_cc -O2 -fweavec-safe -c %s -o %t.o
// RUN: %weavec_cc -O2 -fweavec-safe -DWRAPPERS -c %s -o %t.wrap.o
// RUN: %weavec_cc %t.o %t.wrap.o -o %t
// RUN: env WEAVEC_RT_STATS=1 %t 2>&1 | FileCheck %s
// RUN: %weavec_cc -O0 -fweavec-safe -fweavec-safe-checks=bounds -DONE_FILE %s -o %t.one
// RUN: env WEAVEC_RT_STATS=1 %t.one 2>&1 | FileCheck %s
// The checked build has no pools, and the program does the same.
// RUN: %weavec_cc -O1 -fweavec-safe -fweavec-safe-checks=full -DONE_FILE %s -o %t.full
// RUN: %t.full | FileCheck %s --check-prefix=FULL
// A caller that is not safe says no type.
// RUN: %weavec_cc -O2 -fweavec-safe-checks=bounds -DUNSAFE_CALLER -c %s -o %t.unsafe.o
// RUN: %weavec_cc %t.unsafe.o %t.wrap.o -o %t.unsafe
// RUN: env WEAVEC_RT_STATS=1 %t.unsafe 2>&1 | FileCheck %s --check-prefix=UNSAFE
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct node {
  struct node *WEAVEC_OWNED next;
  int value;
};
struct point {
  int x, y, z, w;
};
void *WEAVEC_OWNED xmalloc(size_t size);
void *WEAVEC_OWNED xcalloc(size_t count, size_t size);
void *WEAVEC_OWNED xzalloc(size_t size);
void *WEAVEC_OWNED xrealloc(void *WEAVEC_OWNED block, size_t size);
void *WEAVEC_OWNED with_note(size_t size, int note);
#if defined(WRAPPERS) || defined(ONE_FILE)
void *WEAVEC_OWNED xmalloc(size_t size) {
  void *block = malloc(size ? size : 1);
  if (block == NULL)
    abort();
  return block;
}
void *WEAVEC_OWNED xcalloc(size_t count, size_t size) {
  char *block = calloc(count, size);
  if (!block)
    abort();
  return block;
}
// (Through another one.)
void *WEAVEC_OWNED xzalloc(size_t size) { return xcalloc(1, size); }
void *WEAVEC_OWNED xrealloc(void *WEAVEC_OWNED block, size_t size) {
  void *more = realloc(block, size);
  if (more == NULL)
    abort();
  return more;
}
// (What it allocates for itself is not what the caller wants.)
void *WEAVEC_OWNED with_note(size_t size, int note) {
  int *kept = malloc(sizeof *kept);
  if (kept == NULL)
    abort();
  *kept = note;
  void *block = xmalloc(size);
  if (*kept != note)
    abort();
  free(kept);
  return block;
}
#endif
#if defined(UNSAFE_CALLER)
int main(void) {
  for (int i = 0; i < 100; i++) {
    struct point *p = xmalloc(sizeof *p);
    p->x = i;
    free(p);
  }
  puts("done");
  // UNSAFE-DAG: done
  // UNSAFE-DAG: {{^}}weavec: runtime: 0 typed allocations
}
#elif !defined(WRAPPERS)
int main(void) {
  int sum = 0;
  for (int i = 0; i < 100; i++) {
    struct node *first = xmalloc(sizeof(struct node));
    first->next = xzalloc(sizeof *first->next);
    first->value = i;
    sum += first->value + first->next->value;
    struct point *p = xcalloc(1, sizeof(*p));
    struct point *q = with_note(sizeof *q, i);
    *q = (struct point){.w = 1};
    sum += p->x + q->w;
    int *numbers = xrealloc(NULL, 4 * sizeof(int));
    numbers[3] = 1;
    numbers = xrealloc(numbers, 400 * sizeof(int));
    sum += numbers[3];
    free(numbers);
    free(p);
    free(q);
    free(first->next);
    free(first);
  }
  printf("sum %d\n", sum);
  // CHECK-DAG: sum 5150
  // (The optimizer may leave the block of `with_note` out.)
  // CHECK-DAG: {{^}}weavec: runtime: {{[67]}}00 typed allocations
  // FULL: sum 5150
}
#endif
