// RFC 0043 amendment 225: lists that are split, merged, joined and reversed in
// place, whose links are assigned late, are the lists that they should be.
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe %s -o %t && %t | FileCheck %s
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t.full
// RUN: %t.full | FileCheck %s
// RUN: %weavec_cc -std=gnu17 -O0 -fweavec-safe %s -o %t.O0 && %t.O0 | FileCheck %s
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>
typedef struct Node {
  int v;
  struct Node *WEAVEC_OWNED next;
} Node;
typedef struct DN {
  int v;
  struct DN *WEAVEC_OWNED next;
  struct DN *prev;
} DN;
typedef struct {
  Node *WEAVEC_OWNED head;
  Node *tail;
} List;
typedef struct {
  DN *WEAVEC_OWNED head;
  DN *tail;
} DL;
static void drop(Node *WEAVEC_OWNED h) {
  while (h) {
    Node *n = h->next;
    free(h);
    h = n;
  }
}
static Node *WEAVEC_OWNED make(int from, int step, int count) {
  Node *h = NULL, **t = &h;
  for (; count > 0; --count, from += step) {
    Node *n = calloc(1, sizeof *n);
    if (!n)
      abort();
    n->v = from;
    *t = n;
    t = &n->next;
  }
  return h;
}
static void show(const char *WEAVEC_NULL_TERMINATED what, const Node *h) {
  printf("%s:", what);
  for (; h; h = h->next)
    printf(" %d", h->v);
  puts("");
}
static bool before(const Node *a, const Node *b) { return a->v < b->v; }
static void showList(const char *WEAVEC_NULL_TERMINATED what, List *l) {
  show(what, l->head);
  if (l->tail)
    printf("  last %d, after it %d\n", l->tail->v, l->tail->next != NULL);
  drop(l->head);
  l->head = NULL;
}
static void push(DL *l, int v) {
  DN *n = calloc(1, sizeof *n);
  if (!n)
    abort();
  n->v = v;
  n->prev = l->tail;
  if (l->tail)
    l->tail->next = n;
  else
    l->head = n;
  l->tail = n;
}
static void showBoth(const char *WEAVEC_NULL_TERMINATED what, DL *l) {
  printf("%s:", what);
  for (const DN *n = l->head; n; n = n->next)
    printf(" %d(%d)", n->v, n->prev ? n->prev->v : -1);
  puts("");
  while (l->head) {
    DN *n = l->head;
    l->head = n->next;
    free(n);
  }
}
static Node *WEAVEC_OWNED partition_tails(Node *WEAVEC_OWNED a) {
  Node *h = NULL, *q = NULL, **t = &h, **u = &q;
  while (a) {
    if (a->v & 1) {
      *t = a;
      t = &a->next;
    } else {
      *u = a;
      u = &a->next;
    }
    a = a->next;
  }
  *u = NULL;
  *t = q;
  return h;
}
static Node *WEAVEC_OWNED partition_for(Node *WEAVEC_OWNED a) {
  Node *h = NULL, *q = NULL, **t = &h, **u = &q;
  for (Node *n; (n = a);) {
    a = n->next;
    if (n->v & 1) {
      *t = n;
      t = &n->next;
    } else {
      *u = n;
      u = &n->next;
    }
  }
  *u = NULL;
  *t = q;
  return h;
}
static Node *WEAVEC_OWNED partition_dummies(Node *WEAVEC_OWNED a, int k) {
  Node lo = {0}, hi = {0}, *l = &lo, *g = &hi;
  while (a) {
    if (a->v < k) {
      l->next = a;
      l = a;
    } else {
      g->next = a;
      g = a;
    }
    a = a->next;
  }
  g->next = NULL;
  l->next = hi.next;
  return lo.next;
}
static Node *WEAVEC_OWNED partition_chained(Node *WEAVEC_OWNED a, int k) {
  Node lo = {0}, hi = {0}, *l = &lo, *g = &hi;
  for (; a; a = a->next) {
    if (a->v < k)
      l = l->next = a;
    else
      g = g->next = a;
  }
  g->next = NULL;
  l->next = hi.next;
  return lo.next;
}
static Node *WEAVEC_OWNED partition_saved(Node *WEAVEC_OWNED a, int k) {
  Node lo = {0}, hi = {0}, *l = &lo, *g = &hi;
  while (a) {
    Node *n = a->next;
    a->next = NULL;
    if (a->v < k) {
      l->next = a;
      l = l->next;
    } else {
      g->next = a;
      g = g->next;
    }
    a = n;
  }
  l->next = hi.next;
  return lo.next;
}
static Node *WEAVEC_OWNED rotate_cursor(Node *WEAVEC_OWNED a, int k) {
  Node **t = &a;
  while (*t && k--)
    t = &(*t)->next;
  Node *rest = *t;
  *t = NULL;
  Node **e = &rest;
  while (*e)
    e = &(*e)->next;
  *e = a;
  return rest;
}
static Node *WEAVEC_OWNED copy_saved(Node *WEAVEC_OWNED a) {
  Node d = {0}, *l = &d;
  while (a) {
    Node *n = a->next;
    l->next = a;
    a->next = NULL;
    l = a;
    a = n;
  }
  return d.next;
}
static Node *WEAVEC_OWNED copy_last(Node *WEAVEC_OWNED a) {
  Node d = {0}, *l = &d;
  while (a) {
    Node *n = a->next;
    l->next = a;
    l = a;
    l->next = NULL;
    a = n;
  }
  return d.next;
}
static Node *WEAVEC_OWNED both_ways(Node *WEAVEC_OWNED a) {
  Node *h = NULL, *t = NULL;
  while (a) {
    Node *n = a->next;
    if (t)
      t->next = a;
    else
      h = a;
    t = a;
    t->next = NULL;
    a = n;
  }
  return h;
}
static Node *WEAVEC_OWNED both_ways_too(Node *WEAVEC_OWNED a) {
  Node *h = NULL, *t = NULL;
  while (a) {
    Node *n = a->next;
    if (t)
      t->next = a;
    else
      h = a;
    a->next = NULL;
    t = a;
    a = n;
  }
  return h;
}
static Node *WEAVEC_OWNED merge_choice(Node *WEAVEC_OWNED a,
                                       Node *WEAVEC_OWNED b) {
  Node d = {0}, *l = &d;
  while (a || b) {
    Node **w = !b || (a && a->v < b->v) ? &a : &b;
    Node *n = *w;
    *w = n->next;
    n->next = NULL;
    l->next = n;
    l = n;
  }
  return d.next;
}
static Node *WEAVEC_OWNED remove_value(Node *WEAVEC_OWNED a, int v) {
  Node d = {0, a}, *p = &d;
  while (p->next) {
    if (p->next->v == v) {
      Node *x = p->next;
      p->next = x->next;
      free(x);
    } else
      p = p->next;
  }
  return d.next;
}
static Node *WEAVEC_OWNED unique(Node *WEAVEC_OWNED a) {
  for (Node *c = a; c && c->next;) {
    if (c->v == c->next->v) {
      Node *x = c->next;
      c->next = x->next;
      free(x);
    } else
      c = c->next;
  }
  return a;
}
static Node *WEAVEC_OWNED rotate(Node *WEAVEC_OWNED a, int k) {
  if (!a)
    return a;
  int n = 1;
  Node *t = a;
  while (t->next) {
    t = t->next;
    n++;
  }
  k %= n;
  if (!k)
    return a;
  Node *p = a;
  for (int i = 0; i < n - k - 1; i++)
    p = p->next;
  Node *h = p->next;
  p->next = NULL;
  t->next = a;
  return h;
}
static Node *WEAVEC_OWNED taken_then_linked(Node *WEAVEC_OWNED a) {
  Node *h = NULL, *t = NULL;
  while (a) {
    Node *n = a;
    a = a->next;
    if (t)
      t->next = n;
    else
      h = n;
    n->next = NULL;
    t = n;
  }
  return h;
}
static Node *WEAVEC_OWNED first_and_last(Node *WEAVEC_OWNED a) {
  Node *h = NULL, *t = NULL;
  while (a) {
    Node *n = a->next;
    if (!h) {
      h = t = a;
    } else {
      t->next = a;
      t = a;
    }
    t->next = NULL;
    a = n;
  }
  return h;
}
static Node *WEAVEC_OWNED first_and_last_chained(Node *WEAVEC_OWNED a) {
  Node *h = NULL, *t = NULL;
  while (a) {
    Node *n = a->next;
    if (!h) {
      h = t = a;
    } else {
      t = t->next = a;
    }
    t->next = NULL;
    a = n;
  }
  return h;
}
static Node *WEAVEC_OWNED merge(Node *WEAVEC_OWNED a, Node *WEAVEC_OWNED b) {
  Node *h = NULL, **t = &h;
  while (a && b) {
    if (a->v < b->v) {
      *t = a;
      a = a->next;
    } else {
      *t = b;
      b = b->next;
    }
    t = &(*t)->next;
  }
  *t = a ? a : b;
  return h;
}
static Node *WEAVEC_OWNED tail_ended(Node *WEAVEC_OWNED a) {
  Node *h = NULL, *t = NULL;
  while (a) {
    Node *n = a;
    a = a->next;
    if (t)
      t->next = n;
    else
      h = n;
    t = n;
  }
  if (t)
    t->next = NULL;
  return h;
}
static Node *WEAVEC_OWNED merge_for(Node *WEAVEC_OWNED a,
                                    bool (*lt)(const Node *, const Node *),
                                    Node *WEAVEC_OWNED b) {
  Node d = {0}, *t = &d;
  for (; a && b; t = t->next)
    if (lt(a, b)) {
      t->next = a;
      a = a->next;
    } else {
      t->next = b;
      b = b->next;
    }
  t->next = a ? a : b;
  return d.next;
}
static Node *WEAVEC_OWNED rotate_last(Node *WEAVEC_OWNED a, int k) {
  if (!a)
    return a;
  Node *t = a;
  while (t->next)
    t = t->next;
  Node *p = a;
  while (k--)
    if (p->next)
      p = p->next;
  Node *h = p->next;
  if (!h)
    return a;
  p->next = NULL;
  t->next = a;
  return h;
}
static void append_saved(Node *WEAVEC_OWNED a, Node *WEAVEC_OWNED *t) {
  while (a) {
    Node *n = a->next;
    *t = a;
    a->next = NULL;
    a = n;
    t = &(*t)->next;
  }
}
static void append_cleared(Node *WEAVEC_OWNED a, Node *WEAVEC_OWNED *t) {
  while (a) {
    Node *n = a->next;
    *t = a;
    a->next = NULL;
    t = &a->next;
    a = n;
  }
}
static void append_through(Node *WEAVEC_OWNED a, Node *WEAVEC_OWNED *t) {
  while (a) {
    Node *n = a->next;
    *t = a;
    (*t)->next = NULL;
    t = &(*t)->next;
    a = n;
  }
}
static void split_two(Node *WEAVEC_OWNED a, Node *WEAVEC_OWNED *t,
                      Node *WEAVEC_OWNED *u) {
  while (a) {
    if (a->v & 1) {
      *t = a;
      t = &a->next;
    } else {
      *u = a;
      u = &a->next;
    }
    a = a->next;
  }
  *t = NULL;
  *u = NULL;
}
static void halves(Node *WEAVEC_OWNED a, Node *WEAVEC_OWNED *front,
                   Node *WEAVEC_OWNED *back) {
  Node *slow = a, *fast = a ? a->next : NULL;
  while (fast) {
    fast = fast->next;
    if (fast) {
      slow = slow->next;
      fast = fast->next;
    }
  }
  *front = a;
  *back = slow ? slow->next : NULL;
  if (slow)
    slow->next = NULL;
}
static void halves_too(Node *WEAVEC_OWNED a, Node *WEAVEC_OWNED *front,
                       Node *WEAVEC_OWNED *back) {
  Node *slow = a, *fast = a;
  if (!a) {
    *front = *back = NULL;
    return;
  }
  while (fast->next && fast->next->next) {
    slow = slow->next;
    fast = fast->next->next;
  }
  *back = slow->next;
  slow->next = NULL;
  *front = a;
}
static void push_both(Node *WEAVEC_OWNED a, Node *WEAVEC_OWNED *even,
                      Node *WEAVEC_OWNED *odd) {
  while (a) {
    Node **t = a->v % 2 ? odd : even;
    Node *n = a;
    a = a->next;
    n->next = *t;
    *t = n;
  }
}
static void ends_chained(Node *WEAVEC_OWNED a, Node *WEAVEC_OWNED *even,
                         Node *WEAVEC_OWNED *odd) {
  while (a) {
    Node *n = a;
    a = a->next;
    if (n->v % 2) {
      *odd = n;
      odd = &n->next;
    } else {
      *even = n;
      even = &n->next;
    }
  }
  *odd = *even = NULL;
}
static void reverse(List *l) {
  Node *a = l->head, *prev = NULL;
  l->tail = a;
  while (a) {
    Node *n = a->next;
    a->next = prev;
    prev = a;
    a = n;
  }
  l->head = prev;
}
static void reverse_last(List *l) {
  Node *prev = NULL, *cur = l->head, *last = l->head;
  while (cur) {
    Node *n = cur->next;
    cur->next = prev;
    prev = cur;
    cur = n;
  }
  l->tail = last;
  l->head = prev;
}
static void append_all(Node *WEAVEC_OWNED a, List *l) {
  while (a) {
    Node *n = a;
    a = a->next;
    n->next = NULL;
    if (l->tail)
      l->tail->next = n;
    else
      l->head = n;
    l->tail = n;
  }
}
static void drain(List *from, List *l) {
  Node *n;
  while ((n = from->head)) {
    from->head = n->next;
    n->next = NULL;
    if (l->tail)
      l->tail->next = n;
    else
      l->head = n;
    l->tail = n;
  }
  from->tail = NULL;
}
static void join(List *from, List *l) {
  if (l->tail)
    l->tail->next = from->head;
  else
    l->head = from->head;
  if (from->tail)
    l->tail = from->tail;
  from->head = from->tail = NULL;
}
static void join_walk(List *from, List *l) {
  if (!l->head) {
    l->head = from->head;
  } else {
    Node *t = l->head;
    while (t->next)
      t = t->next;
    t->next = from->head;
  }
  from->head = NULL;
}
static void reverse_both(DL *l) {
  DN *c = l->head, *p = NULL;
  while (c) {
    DN *n = c->next;
    c->next = p;
    c->prev = n;
    p = c;
    c = n;
  }
  l->head = p;
}
static void reverse_emptied(DL *l) {
  DN *c = l->head, *p = NULL;
  l->head = NULL;
  l->tail = c;
  while (c) {
    DN *n = c->next;
    c->next = p;
    c->prev = n;
    p = c;
    c = n;
  }
  l->head = p;
}
static void one(const char *WEAVEC_NULL_TERMINATED what,
                Node *WEAVEC_OWNED (*run)(Node *WEAVEC_OWNED)) {
  for (int i = 0; i < 6; i += 1 + i) {
    Node *h = run(make(1, 1, i));
    show(what, h);
    drop(h);
  }
}
static void counted(const char *WEAVEC_NULL_TERMINATED what,
                    Node *WEAVEC_OWNED (*run)(Node *WEAVEC_OWNED, int)) {
  for (int i = 1; i < 6; i += 1 + i) {
    Node *h = run(make(1, 1, i), 2);
    show(what, h);
    drop(h);
  }
}
static void two(const char *WEAVEC_NULL_TERMINATED what,
                Node *WEAVEC_OWNED (*run)(Node *WEAVEC_OWNED,
                                          Node *WEAVEC_OWNED)) {
  for (int i = 0; i < 4; ++i) {
    Node *h = run(make(1, 2, i), make(2, 3, i & 2));
    show(what, h);
    drop(h);
  }
}
int main(void) {
  one("partition_tails", partition_tails);
  one("partition_for", partition_for);
  counted("partition_dummies", partition_dummies);
  counted("partition_chained", partition_chained);
  counted("partition_saved", partition_saved);
  counted("rotate_cursor", rotate_cursor);
  one("copy_saved", copy_saved);
  one("copy_last", copy_last);
  one("both_ways", both_ways);
  one("both_ways_too", both_ways_too);
  two("merge_choice", merge_choice);
  counted("remove_value", remove_value);
  one("unique", unique);
  counted("rotate", rotate);
  one("taken_then_linked", taken_then_linked);
  one("first_and_last", first_and_last);
  one("first_and_last_chained", first_and_last_chained);
  two("merge", merge);
  one("tail_ended", tail_ended);
  {
    Node *h = merge_for(make(1, 2, 5), before, make(2, 3, 4));
    show("merge_for", h);
    drop(h);
  }
  counted("rotate_last", rotate_last);
  {
    Node *h = NULL;
    append_saved(make(1, 1, 5), &h);
    show("append_saved", h);
    drop(h);
  }
  {
    Node *h = NULL;
    append_cleared(make(1, 1, 5), &h);
    show("append_cleared", h);
    drop(h);
  }
  {
    Node *h = NULL;
    append_through(make(1, 1, 5), &h);
    show("append_through", h);
    drop(h);
  }
  {
    Node *a = NULL, *b = NULL;
    split_two(make(1, 1, 6), &a, &b);
    show("split_two", a);
    show("and", b);
    drop(a);
    drop(b);
  }
  {
    Node *a = NULL, *b = NULL;
    halves(make(1, 1, 6), &a, &b);
    show("halves", a);
    show("and", b);
    drop(a);
    drop(b);
  }
  {
    Node *a = NULL, *b = NULL;
    halves_too(make(1, 1, 6), &a, &b);
    show("halves_too", a);
    show("and", b);
    drop(a);
    drop(b);
  }
  {
    Node *a = NULL, *b = NULL;
    push_both(make(1, 1, 6), &a, &b);
    show("push_both", a);
    show("and", b);
    drop(a);
    drop(b);
  }
  {
    Node *a = NULL, *b = NULL;
    ends_chained(make(1, 1, 6), &a, &b);
    show("ends_chained", a);
    show("and", b);
    drop(a);
    drop(b);
  }
  {
    List l = {0};
    append_all(make(1, 1, 5), &l);
    reverse(&l);
    showList("reverse", &l);
  }
  {
    List l = {0};
    append_all(make(1, 1, 5), &l);
    reverse_last(&l);
    showList("reverse_last", &l);
  }
  {
    List l = {0};
    append_all(make(1, 1, 3), &l);
    append_all(make(9, 1, 3), &l);
    showList("append_all", &l);
  }
  for (int i = 0; i < 4; ++i) {
    List a = {0}, b = {0};
    append_all(make(1, 1, i & 1 ? 3 : 0), &a);
    append_all(make(9, 1, i & 2 ? 3 : 0), &b);
    drain(&a, &b);
    show("drain", b.head);
    drop(b.head);
    b.head = NULL;
    drop(a.head);
    a.head = NULL;
  }
  for (int i = 0; i < 4; ++i) {
    List a = {0}, b = {0};
    append_all(make(1, 1, i & 1 ? 3 : 0), &a);
    append_all(make(9, 1, i & 2 ? 3 : 0), &b);
    join(&a, &b);
    show("join", b.head);
    drop(b.head);
    b.head = NULL;
    drop(a.head);
    a.head = NULL;
  }
  for (int i = 0; i < 4; ++i) {
    List a = {0}, b = {0};
    append_all(make(1, 1, i & 1 ? 3 : 0), &a);
    append_all(make(9, 1, i & 2 ? 3 : 0), &b);
    join_walk(&a, &b);
    show("join_walk", b.head);
    drop(b.head);
    b.head = NULL;
    drop(a.head);
    a.head = NULL;
  }
  {
    DL l = {0};
    for (int i = 0; i < 4; ++i)
      push(&l, i);
    reverse_both(&l);
    showBoth("reverse_both", &l);
  }
  {
    DL l = {0};
    for (int i = 0; i < 4; ++i)
      push(&l, i);
    reverse_emptied(&l);
    showBoth("reverse_emptied", &l);
  }
  return 0;
}

// CHECK: partition_tails:
// CHECK-NEXT: partition_tails: 1
// CHECK-NEXT: partition_tails: 1 3 2
// CHECK-NEXT: partition_for:
// CHECK-NEXT: partition_for: 1
// CHECK-NEXT: partition_for: 1 3 2
// CHECK-NEXT: partition_dummies: 1
// CHECK-NEXT: partition_dummies: 1 2 3
// CHECK-NEXT: partition_chained: 1
// CHECK-NEXT: partition_chained: 1 2 3
// CHECK-NEXT: partition_saved: 1
// CHECK-NEXT: partition_saved: 1 2 3
// CHECK-NEXT: rotate_cursor: 1
// CHECK-NEXT: rotate_cursor: 3 1 2
// CHECK-NEXT: copy_saved:
// CHECK-NEXT: copy_saved: 1
// CHECK-NEXT: copy_saved: 1 2 3
// CHECK-NEXT: copy_last:
// CHECK-NEXT: copy_last: 1
// CHECK-NEXT: copy_last: 1 2 3
// CHECK-NEXT: both_ways:
// CHECK-NEXT: both_ways: 1
// CHECK-NEXT: both_ways: 1 2 3
// CHECK-NEXT: both_ways_too:
// CHECK-NEXT: both_ways_too: 1
// CHECK-NEXT: both_ways_too: 1 2 3
// CHECK-NEXT: merge_choice:
// CHECK-NEXT: merge_choice: 1
// CHECK-NEXT: merge_choice: 1 2 3 5
// CHECK-NEXT: merge_choice: 1 2 3 5 5
// CHECK-NEXT: remove_value: 1
// CHECK-NEXT: remove_value: 1 3
// CHECK-NEXT: unique:
// CHECK-NEXT: unique: 1
// CHECK-NEXT: unique: 1 2 3
// CHECK-NEXT: rotate: 1
// CHECK-NEXT: rotate: 2 3 1
// CHECK-NEXT: taken_then_linked:
// CHECK-NEXT: taken_then_linked: 1
// CHECK-NEXT: taken_then_linked: 1 2 3
// CHECK-NEXT: first_and_last:
// CHECK-NEXT: first_and_last: 1
// CHECK-NEXT: first_and_last: 1 2 3
// CHECK-NEXT: first_and_last_chained:
// CHECK-NEXT: first_and_last_chained: 1
// CHECK-NEXT: first_and_last_chained: 1 2 3
// CHECK-NEXT: merge:
// CHECK-NEXT: merge: 1
// CHECK-NEXT: merge: 1 2 3 5
// CHECK-NEXT: merge: 1 2 3 5 5
// CHECK-NEXT: tail_ended:
// CHECK-NEXT: tail_ended: 1
// CHECK-NEXT: tail_ended: 1 2 3
// CHECK-NEXT: merge_for: 1 2 3 5 5 7 8 9 11
// CHECK-NEXT: rotate_last: 1
// CHECK-NEXT: rotate_last: 1 2 3
// CHECK-NEXT: append_saved: 1 2 3 4 5
// CHECK-NEXT: append_cleared: 1 2 3 4 5
// CHECK-NEXT: append_through: 1 2 3 4 5
// CHECK-NEXT: split_two: 1 3 5
// CHECK-NEXT: and: 2 4 6
// CHECK-NEXT: halves: 1 2 3
// CHECK-NEXT: and: 4 5 6
// CHECK-NEXT: halves_too: 1 2 3
// CHECK-NEXT: and: 4 5 6
// CHECK-NEXT: push_both: 6 4 2
// CHECK-NEXT: and: 5 3 1
// CHECK-NEXT: ends_chained: 2 4 6
// CHECK-NEXT: and: 1 3 5
// CHECK-NEXT: reverse: 5 4 3 2 1
// CHECK-NEXT:   last 1, after it 0
// CHECK-NEXT: reverse_last: 5 4 3 2 1
// CHECK-NEXT:   last 1, after it 0
// CHECK-NEXT: append_all: 1 2 3 9 10 11
// CHECK-NEXT:   last 11, after it 0
// CHECK-NEXT: drain:
// CHECK-NEXT: drain: 1 2 3
// CHECK-NEXT: drain: 9 10 11
// CHECK-NEXT: drain: 9 10 11 1 2 3
// CHECK-NEXT: join:
// CHECK-NEXT: join: 1 2 3
// CHECK-NEXT: join: 9 10 11
// CHECK-NEXT: join: 9 10 11 1 2 3
// CHECK-NEXT: join_walk:
// CHECK-NEXT: join_walk: 1 2 3
// CHECK-NEXT: join_walk: 9 10 11
// CHECK-NEXT: join_walk: 9 10 11 1 2 3
// CHECK-NEXT: reverse_both: 3(-1) 2(3) 1(2) 0(1)
// CHECK-NEXT: reverse_emptied: 3(-1) 2(3) 1(2) 0(1)
