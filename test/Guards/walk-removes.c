// Nodes taken out of a list as it is walked (RFC 0043, amendment 150): what
// 'next' points to is the list's, and nothing is released twice or lost.
// RUN: %weavec_cc -std=gnu11 -O0 -fweavec-safe %s -o %t && env WEAVEC_RT_LEAKS=1 %t | FileCheck %s
// RUN: %weavec_cc -std=gnu11 -O2 -fweavec-safe %s -o %t && env WEAVEC_RT_LEAKS=1 %t | FileCheck %s
// RUN: %weavec_cc -std=gnu11 -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t && %t | FileCheck %s
// RUN: %weavec_cc -std=gnu11 -O2 -fweavec-safe -fweavec-checks=verify %s -o %t && %t 2>&1 | FileCheck %s
// CHECK: 0 1 2 3 4 5 6 7 8 9 10 11 11 10 9 8 7 6 5 4 3 2 1 0 ;
// CHECK-NEXT: 1 2 3 5 6 7 9 10 11 11 10 9 7 6 5 3 2 1 ;
// CHECK-NEXT: 1 2 5 6 9 10 10 9 6 5 2 1 ;
// CHECK-NEXT: 1 5 9 9 5 1 ;
// CHECK-NEXT: 2 6 10 10 6 2 ;
// CHECK-NEXT: ;
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>
struct t {
  int id, wait;
  struct t *WEAVEC_OWNED next;
  struct t *prev;
};
struct ts {
  struct t *WEAVEC_OWNED first;
  struct t *last;
};
struct sc {
  struct ts ready, waiting;
};
static void take(struct ts *s, struct t *t) {
  if (t->next)
    t->next->prev = t->prev;
  else
    s->last = t->prev;
  if (t->prev)
    t->prev->next = t->next;
  else
    s->first = t->next;
  t->next = NULL;
  t->prev = NULL;
}
static void c1(struct ts *s) {
  struct t *t, *next;
  for (t = s->first; t; t = next) {
    next = t->next;
    if (--t->wait == 0) {
      take(s, t);
      free(t);
    }
  }
}
static void c4(struct ts *s) {
  struct t *t = s->first;
  while (t) {
    struct t *next = t->next, *prev = t->prev;
    if (--t->wait == 0) {
      if (next)
        next->prev = prev;
      else
        s->last = prev;
      if (prev)
        prev->next = next;
      else
        s->first = next;
      free(t);
    }
    t = next;
  }
}
static void m1(struct sc *s) {
  struct t *t, *next;
  for (t = s->waiting.first; t; t = next) {
    next = t->next;
    if (--t->wait == 0) {
      if (t->next)
        t->next->prev = t->prev;
      else
        s->waiting.last = t->prev;
      if (t->prev)
        t->prev->next = t->next;
      else
        s->waiting.first = t->next;
      t->next = NULL;
      t->prev = s->ready.last;
      if (s->ready.first == NULL)
        s->ready.first = t;
      else
        s->ready.last->next = t;
      s->ready.last = t;
    }
  }
}
static void add(struct ts *s, int id, int wait) {
  struct t *t = calloc(1, sizeof *t);
  if (!t)
    abort();
  t->id = id;
  t->wait = wait;
  t->prev = s->last;
  if (s->first == NULL)
    s->first = t;
  else
    s->last->next = t;
  s->last = t;
}
static void show(const struct ts *s) {
  for (const struct t *t = s->first; t; t = t->next)
    printf("%d ", t->id);
  for (const struct t *t = s->last; t; t = t->prev)
    printf("%d ", t->id);
  puts(";");
}
static void drain(struct ts *s) {
  while (s->first) {
    struct t *t = s->first;
    s->first = t->next;
    free(t);
  }
}
int main(void) {
  struct sc s = {0};
  for (int i = 0; i < 12; i++)
    add(&s.waiting, i, 1 + (i * 7) % 4);
  show(&s.waiting);
  c1(&s.waiting);
  show(&s.waiting);
  c4(&s.waiting);
  show(&s.waiting);
  m1(&s);
  show(&s.waiting);
  show(&s.ready);
  c1(&s.waiting);
  show(&s.waiting);
  drain(&s.ready);
  drain(&s.waiting);
}
