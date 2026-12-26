// A list whose links are in a struct that each node embeds (RFC 0043,
// amendment 149): found or made, taken out as it is walked, and replaced.
// RUN: %weavec_cc -std=gnu11 -O0 -fweavec-safe %s -o %t && env WEAVEC_RT_LEAKS=1 %t | FileCheck %s
// RUN: %weavec_cc -std=gnu11 -O2 -fweavec-safe %s -o %t && env WEAVEC_RT_LEAKS=1 %t | FileCheck %s
// RUN: %weavec_cc -std=gnu11 -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t && %t | FileCheck %s
// RUN: %weavec_cc -std=gnu11 -O2 -fweavec-safe -fweavec-checks=verify %s -o %t && %t 2>&1 | FileCheck %s
// CHECK: 6 5 4 3 2 1 0
// CHECK-NEXT: 46 5 4 33 2 1 40
// CHECK-NEXT: 46 5 4 33 2 1 40
// CHECK-NEXT: 46 5 4 2 1 40
// CHECK-NEXT: 5 2
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>
struct t {
  int id, wait;
  struct {
    struct t *WEAVEC_OWNED next;
    struct t *prev;
    struct t * WEAVEC_OWNED * at;
  } link;
};
struct ts {
  struct t *WEAVEC_OWNED first;
  struct t *last;
};
static struct t *find(struct ts *s, int id) {
  struct t *n;
  for (n = s->first; n; n = n->link.next)
    if (n->id == id)
      return n;
  return NULL;
}
static struct t *get(struct ts *WEAVEC_ESCAPES s, int id) {
  struct t *n;
  for (n = s->first; n; n = n->link.next)
    if (n->id == id)
      return n;
  n = calloc(1, sizeof *n);
  if (!n)
    abort();
  n->id = id;
  n->wait = 1 + id % 3;
  if (s->first != NULL) {
    s->first->link.at = &n->link.next;
    s->first->link.prev = n;
  } else {
    s->last = n;
  }
  n->link.at = &s->first;
  n->link.next = s->first;
  s->first = n;
  return n;
}
static void cut(struct ts *s, struct t *n) {
  if (n->link.next != NULL) {
    n->link.next->link.at = n->link.at;
    n->link.next->link.prev = n->link.prev;
  } else {
    s->last = n->link.prev;
  }
  *n->link.at = n->link.next;
  n->link.next = NULL;
  free(n);
}
static void tick(struct ts *s) {
  struct t *n, *next;
  for (n = s->first; n; n = next) {
    next = n->link.next;
    if (--n->wait <= 0) {
      if (next != NULL) {
        next->link.at = n->link.at;
        next->link.prev = n->link.prev;
      } else {
        s->last = n->link.prev;
      }
      *n->link.at = next;
      free(n);
    }
  }
}
static void swap(struct ts *s, int id, int to) {
  struct t *old = find(s, id);
  if (!old)
    return;
  struct t *n = calloc(1, sizeof *n);
  if (!n)
    abort();
  n->id = to;
  n->wait = 2;
  if (old->link.next != NULL) {
    old->link.next->link.at = &n->link.next;
    old->link.next->link.prev = n;
  } else {
    s->last = n;
  }
  n->link.at = old->link.at;
  n->link.prev = old->link.prev;
  n->link.next = old->link.next;
  *old->link.at = n;
  old->link.next = NULL;
  free(old);
}
static void show(const struct ts *s) {
  for (const struct t *n = s->first; n; n = n->link.next)
    printf("%d ", n->id);
  puts("");
}
static void drain(struct ts *s) {
  while (s->first)
    cut(s, s->first);
}
int main(void) {
  struct ts s = {0};
  for (int i = 0; i < 9; i++)
    get(&s, i % 7);
  show(&s);
  swap(&s, 3, 33);
  swap(&s, 0, 40);
  swap(&s, 6, 46);
  show(&s);
  tick(&s);
  show(&s);
  struct t *n = find(&s, 33);
  if (n)
    cut(&s, n);
  show(&s);
  tick(&s);
  show(&s);
  drain(&s);
  if (s.first)
    abort();
}
