// RFC 0043 amendment 120: a node takes the place of another, `r->next =
// old->next; … old->prev->next = r;`, which leaves the list there.
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t && %t | FileCheck %s
// RUN: %weavec_cc -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t.full
// RUN: %t.full | FileCheck %s
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct n {
  struct n *WEAVEC_OWNED next;
  struct n *prev;
  int v;
};
struct l {
  struct n *WEAVEC_OWNED head;
  struct n *tail;
};
void r1(struct n *old, struct n *WEAVEC_OWNED r) {
  r->next = old->next;
  r->prev = old->prev;
  if (r->next)
    r->next->prev = r;
  old->prev->next = r;
  old->next = NULL;
  free(old);
}
void r2(struct l *l, struct n *old, struct n *WEAVEC_OWNED r) {
  r->next = old->next;
  r->prev = old->prev;
  if (old->prev)
    old->prev->next = r;
  else
    l->head = r;
  if (r->next)
    r->next->prev = r;
  else
    l->tail = r;
  free(old);
}
void r3(struct l *l, struct n *old, struct n *WEAVEC_OWNED r) {
  r->prev = old->prev;
  r->next = old->next;
  if (l->head == old)
    l->head = r;
  else
    r->prev->next = r;
  if (r->next != NULL)
    r->next->prev = r;
  old->next = NULL;
  old->prev = NULL;
  free(old);
}
struct n *WEAVEC_OWNED r4(struct l *l, struct n *old,
                          struct n *WEAVEC_OWNED r) {
  r->next = old->next;
  if (l->head == old)
    l->head = r;
  else {
    struct n *p = l->head;
    while (p->next != old)
      p = p->next;
    p->next = r;
  }
  old->next = NULL;
  return old;
}
void r5(struct l *l, int v, int w) {
  struct n **at = &l->head;
  while (*at && (*at)->v != v)
    at = &(*at)->next;
  struct n *old = *at;
  if (!old)
    return;
  struct n *r = calloc(1, sizeof *r);
  if (!r)
    return;
  r->v = w;
  r->next = old->next;
  *at = r;
  old->next = NULL;
  free(old);
}
void i1(struct n *WEAVEC_ESCAPES at, struct n *WEAVEC_OWNED r) {
  r->next = at->next;
  r->prev = at;
  if (at->next)
    at->next->prev = r;
  at->next = r;
}
struct t {
  struct t *WEAVEC_OWNED left, *WEAVEC_OWNED right;
  struct t *up;
  int v;
};
void t1(struct t *old, struct t *WEAVEC_OWNED r) {
  r->left = old->left;
  r->right = old->right;
  r->up = old->up;
  if (r->left)
    r->left->up = r;
  if (r->right)
    r->right->up = r;
  if (old->up->left == old)
    old->up->left = r;
  else
    old->up->right = r;
  old->left = old->right = NULL;
  free(old);
}
static struct n *WEAVEC_OWNED mk(int v) {
  struct n *n = calloc(1, sizeof *n);
  if (!n)
    exit(1);
  n->v = v;
  return n;
}
static void push(struct l *l, int v) {
  struct n *n = mk(v);
  if (l->head) {
    n->prev = l->tail;
    l->tail->next = n;
  } else
    l->head = n;
  l->tail = n;
}
static void show(struct l *l) {
  for (struct n *n = l->head; n; n = n->next)
    printf("%d ", n->v);
  puts("");
}
int main(void) {
  struct l l = {0};
  for (int i = 1; i < 6; i++)
    push(&l, i);
  r1(l.head->next, mk(12));
  show(&l);
  r2(&l, l.head, mk(11));
  show(&l);
  r2(&l, l.head->next->next, mk(13));
  show(&l);
  r3(&l, l.head, mk(21));
  show(&l);
  r3(&l, l.tail, mk(25));
  show(&l);
  free(r4(&l, l.head->next, mk(32)));
  show(&l);
  r5(&l, 13, 43);
  show(&l);
  i1(l.head, mk(7));
  show(&l);
  while (l.head) {
    struct n *next = l.head->next;
    free(l.head);
    l.head = next;
  }
  return 0;
}
// CHECK: 1 12 3 4 5
// CHECK-NEXT: 11 12 3 4 5
// CHECK-NEXT: 11 12 13 4 5
// CHECK-NEXT: 21 12 13 4 5
// CHECK-NEXT: 21 12 13 4 25
// CHECK-NEXT: 21 32 13 4 25
// CHECK-NEXT: 21 32 43 4 25
// CHECK-NEXT: 21 7 32 43 4 25
