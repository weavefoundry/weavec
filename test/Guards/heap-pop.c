// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe %s -o %t && %t | FileCheck %s
// RUN: %weavec_cc -std=gnu17 -O0 -fweavec-safe %s -o %t && %t | FileCheck %s
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe -fweavec-checks=verify %s -o %t && env WEAVEC_RT_LEAKS=1 %t | FileCheck %s
//
// RFC 0043, amendment 267: the first element of a heap, taken out, also where
// it was the only one. The compiler clears the places that no longer own.

#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

typedef struct Event {
  int at;
} Event;
typedef struct {
  Event *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(room) all;
  size_t count, room;
} Heap;

static void push(Heap *h, int at) {
  if (h->count == h->room) {
    size_t room = h->room ? 2 * h->room : 2;
    Event **more = realloc(h->all, room * sizeof *more);
    if (!more)
      abort();
    for (size_t i = h->room; i < room; i++)
      more[i] = NULL;
    h->all = more;
    h->room = room;
  }
  Event *e = malloc(sizeof *e);
  if (!e)
    abort();
  e->at = at;
  size_t i = h->count++;
  h->all[i] = e;
  while (i > 0 && h->all[(i - 1) / 2]->at > h->all[i]->at) {
    Event *up = h->all[(i - 1) / 2];
    h->all[(i - 1) / 2] = h->all[i];
    h->all[i] = up;
    i = (i - 1) / 2;
  }
}

static Event *WEAVEC_OWNED pop(Heap *h) {
  if (h->count == 0)
    return NULL;
  Event *top = h->all[0];
  Event *last = h->all[--h->count];
  if (h->count == 0)
    return top;
  size_t i = 0;
  for (;;) {
    size_t kid = 2 * i + 1;
    if (kid >= h->count)
      break;
    if (kid + 1 < h->count && h->all[kid + 1]->at < h->all[kid]->at)
      kid++;
    if (h->all[kid]->at >= last->at)
      break;
    h->all[i] = h->all[kid];
    i = kid;
  }
  h->all[i] = last;
  return top;
}

int main(void) {
  Heap h = {0};
  for (int round = 0; round < 3; round++) {
    for (int i = 0; i < 9; i++)
      push(&h, (i * 7 + round) % 10);
    for (Event *e = pop(&h); e; e = pop(&h)) {
      printf("%d ", e->at);
      free(e);
    }
    printf("| %zu\n", h.count);
  }
  free(h.all);
  return 0;
}

// CHECK: 0 1 2 4 5 6 7 8 9 | 0
// CHECK-NEXT: 0 1 2 3 5 6 7 8 9 | 0
// CHECK-NEXT: 0 1 2 3 4 6 7 8 9 | 0
