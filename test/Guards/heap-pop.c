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

// (Amendment 351: the test stands after the loop.)
static Event *WEAVEC_OWNED popLate(Heap *h) {
  if (!h->count)
    return NULL;
  Event *top = h->all[0], *last = h->all[--h->count];
  size_t i = 0, kid;
  while ((kid = 2 * i + 1) < h->count) {
    if (kid + 1 < h->count && h->all[kid + 1]->at < h->all[kid]->at)
      kid++;
    if (h->all[kid]->at >= last->at)
      break;
    h->all[i] = h->all[kid];
    i = kid;
  }
  if (h->count > 0)
    h->all[i] = last;
  return top;
}

typedef struct Timer {
  int due;
  Event *WEAVEC_OWNED event;
} Timer;
typedef struct {
  Timer *WEAVEC_OWNED WEAVEC_COUNTED_BY(room) all;
  int count, room;
} Timers;

static void arm(Timers *t, int due) {
  if (t->count == t->room) {
    int room = t->room ? 2 * t->room : 2;
    Timer *more = calloc(room, sizeof *more);
    if (!more)
      abort();
    for (int i = 0; i < t->count; i++) {
      more[i] = t->all[i];
      t->all[i] = (Timer){0};
    }
    free(t->all);
    t->all = more;
    t->room = room;
  }
  Timer next = {due, malloc(sizeof(Event))};
  if (!next.event)
    abort();
  next.event->at = -due;
  int i = t->count++;
  while (i > 0 && t->all[(i - 1) / 2].due > next.due) {
    t->all[i] = t->all[(i - 1) / 2];
    i = (i - 1) / 2;
  }
  t->all[i] = next;
}

static Timer fire(Timers *t) {
  if (t->count == 0)
    abort();
  Timer top = t->all[0], last = t->all[--t->count];
  int i = 0;
  while (2 * i + 1 < t->count) {
    int kid = 2 * i + 1;
    if (kid + 1 < t->count && t->all[kid + 1].due < t->all[kid].due)
      kid++;
    if (last.due <= t->all[kid].due)
      break;
    t->all[i] = t->all[kid];
    i = kid;
  }
  if (t->count > 0)
    t->all[i] = last;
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
  for (int i = 0; i < 9; i++)
    push(&h, i * 5 % 9);
  for (Event *e = popLate(&h); e; e = popLate(&h)) {
    printf("%d ", e->at);
    free(e);
  }
  puts("late");
  free(h.all);
  Timers t = {0};
  for (int i = 0; i < 10; i++)
    arm(&t, 1 + i * 3 % 10);
  while (t.count > 0) {
    Timer next = fire(&t);
    printf("%d%d ", next.due, next.event->at);
    free(next.event);
  }
  puts("fired");
  free(t.all);
  return 0;
}

// CHECK: 0 1 2 4 5 6 7 8 9 | 0
// CHECK-NEXT: 0 1 2 3 5 6 7 8 9 | 0
// CHECK-NEXT: 0 1 2 3 4 6 7 8 9 | 0
// CHECK-NEXT: 0 1 2 3 4 5 6 7 8 late
// CHECK-NEXT: 1-1 2-2 3-3 4-4 5-5 6-6 7-7 8-8 9-9 10-10 fired
