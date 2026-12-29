// RFC 0043 amendment 225: `*tail = a; a = a->next;` leaves the link of the node
// that was stored, until the next turn assigns it: every path does, before
// anything reads it.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdbool.h>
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
void drop(Node *WEAVEC_OWNED h);
void use(const Node *n);
int program(void);

// Accepted: each link is assigned again before anything reads it.

void split_two(Node *WEAVEC_OWNED a, Node *WEAVEC_OWNED *t,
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
Node *WEAVEC_OWNED partition_tails(Node *WEAVEC_OWNED a) {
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
Node *WEAVEC_OWNED partition_for(Node *WEAVEC_OWNED a) {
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
Node *WEAVEC_OWNED partition_dummies(Node *WEAVEC_OWNED a, int k) {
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
Node *WEAVEC_OWNED partition_chained(Node *WEAVEC_OWNED a, int k) {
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
Node *WEAVEC_OWNED partition_saved(Node *WEAVEC_OWNED a, int k) {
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
Node *WEAVEC_OWNED rotate_cursor(Node *WEAVEC_OWNED a, int k) {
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
void halves(Node *WEAVEC_OWNED a, Node *WEAVEC_OWNED *front,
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
void halves_too(Node *WEAVEC_OWNED a, Node *WEAVEC_OWNED *front,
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
void append_saved(Node *WEAVEC_OWNED a, Node *WEAVEC_OWNED *t) {
  while (a) {
    Node *n = a->next;
    *t = a;
    a->next = NULL;
    a = n;
    t = &(*t)->next;
  }
}
void append_cleared(Node *WEAVEC_OWNED a, Node *WEAVEC_OWNED *t) {
  while (a) {
    Node *n = a->next;
    *t = a;
    a->next = NULL;
    t = &a->next;
    a = n;
  }
}
void append_through(Node *WEAVEC_OWNED a, Node *WEAVEC_OWNED *t) {
  while (a) {
    Node *n = a->next;
    *t = a;
    (*t)->next = NULL;
    t = &(*t)->next;
    a = n;
  }
}
Node *WEAVEC_OWNED copy_saved(Node *WEAVEC_OWNED a) {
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
Node *WEAVEC_OWNED copy_last(Node *WEAVEC_OWNED a) {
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
Node *WEAVEC_OWNED both_ways(Node *WEAVEC_OWNED a) {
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
Node *WEAVEC_OWNED both_ways_too(Node *WEAVEC_OWNED a) {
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
Node *WEAVEC_OWNED merge_choice(Node *WEAVEC_OWNED a, Node *WEAVEC_OWNED b) {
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
Node *WEAVEC_OWNED remove_value(Node *WEAVEC_OWNED a, int v) {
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
Node *WEAVEC_OWNED unique(Node *WEAVEC_OWNED a) {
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
Node *WEAVEC_OWNED rotate(Node *WEAVEC_OWNED a, int k) {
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
Node *WEAVEC_OWNED taken_then_linked(Node *WEAVEC_OWNED a) {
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
Node *WEAVEC_OWNED first_and_last(Node *WEAVEC_OWNED a) {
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
Node *WEAVEC_OWNED first_and_last_chained(Node *WEAVEC_OWNED a) {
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
void reverse(List *l) {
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
void reverse_last(List *l) {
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
void append_all(Node *WEAVEC_OWNED a, List *l) {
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
void drain(List *from, List *l) {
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
void join(List *from, List *l) {
  if (l->tail)
    l->tail->next = from->head;
  else
    l->head = from->head;
  if (from->tail)
    l->tail = from->tail;
  from->head = from->tail = NULL;
}
void join_walk(List *from, List *l) {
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
Node *WEAVEC_OWNED merge(Node *WEAVEC_OWNED a, Node *WEAVEC_OWNED b) {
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
Node *WEAVEC_OWNED tail_ended(Node *WEAVEC_OWNED a) {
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
void push_both(Node *WEAVEC_OWNED a, Node *WEAVEC_OWNED *even,
               Node *WEAVEC_OWNED *odd) {
  while (a) {
    Node **t = a->v % 2 ? odd : even;
    Node *n = a;
    a = a->next;
    n->next = *t;
    *t = n;
  }
}
void ends_chained(Node *WEAVEC_OWNED a, Node *WEAVEC_OWNED *even,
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
Node *WEAVEC_OWNED merge_for(Node *WEAVEC_OWNED a,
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
void reverse_both(DL *l) {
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
void reverse_emptied(DL *l) {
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
Node *WEAVEC_OWNED rotate_last(Node *WEAVEC_OWNED a, int k) {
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
void split_reads(Node *WEAVEC_OWNED a, int k) {
  Node *t = a;
  while (t->next)
    t = t->next;
  Node *p = a;
  while (k--)
    if (p->next)
      p = p->next;
  Node *h = p->next;
  p->next = NULL;
  use(t);
  drop(a);
  drop(h);
}

void copied_twice(List *l) {
  Node *WEAVEC_OWNED cur = l->head;
  Node *last = l->head;
  l->head = NULL;
  use(last);
  drop(cur);
}
void compared(List *l) {
  Node *WEAVEC_OWNED cur = l->head;
  if (cur == l->head)
    use(cur);
  l->head = NULL;
  drop(cur);
}

// Rejected.

Node *WEAVEC_OWNED left_early(Node *WEAVEC_OWNED a) {
  Node *h = NULL, **t = &h;
  while (a) {
    *t = a;
// expected-error@+1 {{'a->next' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    a = a->next;
    t = &(*t)->next;
    if (a && a->v < 0)
// expected-error@+1 {{returning while 'a' may still own its block [weavec-safe:owner-leak]}}
      return h;
  }
  *t = NULL;
  return h;
}
Node *WEAVEC_OWNED reads_stale(Node *WEAVEC_OWNED a) {
  Node *h = NULL, **t = &h;
  while (a) {
    *t = a;
// expected-error@+1 {{'a->next' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    a = a->next;
    t = &(*t)->next;
    if (*t)
      use(*t);
  }
  *t = NULL;
  return h;
}
Node *WEAVEC_OWNED starts_again(Node *WEAVEC_OWNED a) {
  Node *h = NULL, **t = &h;
  while (a) {
    *t = a;
// expected-error@+1 {{'a->next' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    a = a->next;
    t = &(*t)->next;
    t = &h;
  }
  *t = NULL;
  return h;
}
void calls(Node *WEAVEC_OWNED a, Node *WEAVEC_OWNED *out) {
  Node **t = out;
  while (a) {
    Node *n = a;
    a = a->next;
// expected-error@+1 {{'n' is moved into '*t' while 'n->next' was moved out of it and not assigned [weavec-safe:owner-moved]}}
    *t = n;
    t = &n->next;
    program();
  }
  *t = NULL;
// expected-error@+1 {{'(*out)->next' is left moved when 'calls' returns [weavec-safe:owner-moved]}}
}
Node *WEAVEC_OWNED last_not_ended(Node *WEAVEC_OWNED a) {
  Node *h = NULL, *t = NULL;
  while (a) {
    Node *n = a;
    a = a->next;
    if (t)
// expected-error@+1 {{'n' is moved into 't->next' while 'n->next' was moved out of it and not assigned [weavec-safe:owner-moved]}}
      t->next = n;
    else
// expected-error@+1 {{'n' is moved into 'h' while 'n->next' was moved out of it and not assigned [weavec-safe:owner-moved]}}
      h = n;
    t = n;
  }
// expected-error@+1 {{'h' is returned while 'h->next' was moved out of it and not assigned [weavec-safe:owner-moved]}}
  return h;
}
Node *WEAVEC_OWNED some_only(Node *WEAVEC_OWNED a) {
  Node *h = NULL, *t = NULL;
  while (a) {
    Node *n = a;
    a = a->next;
    if (t)
// expected-error@+1 {{'n' is moved into 't->next' while 'n->next' was moved out of it and not assigned [weavec-safe:owner-moved]}}
      t->next = n;
    else
// expected-error@+2 {{'n' is moved into 'h' while 'n->next' was moved out of it and not assigned [weavec-safe:owner-moved]}}
// expected-error@+1 {{'h' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
      h = n;
    if (n->v)
      t = n;
  }
  if (t)
    t->next = NULL;
// expected-error@+1 {{'h' is returned while 'h->next' was moved out of it and not assigned [weavec-safe:owner-moved]}}
  return h;
}
void one_not_ended(Node *WEAVEC_OWNED a, Node *WEAVEC_OWNED *even,
                   Node *WEAVEC_OWNED *odd) {
  while (a) {
    Node *n = a;
    a = a->next;
    if (n->v % 2) {
// expected-error@+1 {{'n' is moved into '*odd' while 'n->next' was moved out of it and not assigned [weavec-safe:owner-moved]}}
      *odd = n;
      odd = &n->next;
    } else {
// expected-error@+1 {{'n' is moved into '*even' while 'n->next' was moved out of it and not assigned [weavec-safe:owner-moved]}}
      *even = n;
      even = &n->next;
    }
  }
  *odd = NULL;
}
Node *WEAVEC_OWNED loses_rest(Node *WEAVEC_OWNED a, Node *WEAVEC_OWNED b) {
  Node *h = NULL, **t = &h;
  while (a && b) {
    if (a->v <= b->v) {
      *t = a;
      a = a->next;
    } else {
      *t = b;
      b = b->next;
    }
    t = &(*t)->next;
  }
  *t = a;
// expected-error@+1 {{returning while 'b' may still own its block [weavec-safe:owner-leak]}}
  return h;
}
Node *WEAVEC_OWNED reads_first(Node *WEAVEC_OWNED a) {
  Node *h = NULL, **t = &h;
  Node *p = a;
  while (a) {
    *t = a;
// expected-error@+1 {{'a->next' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    a = a->next;
    t = &(*t)->next;
// expected-error@+1 {{'p' points into what 'a->next' owned before it was moved into 'a' [weavec-safe:stale-borrow]}}
    use(p);
  }
  *t = NULL;
  return h;
}
Node *WEAVEC_OWNED copies_node(Node *WEAVEC_OWNED a) {
  Node *h = NULL, **t = &h;
  while (a) {
    *t = a;
// expected-error@+1 {{'a->next' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    a = a->next;
// expected-error@+1 {{the owners in '**t' are moved out and it still holds them [weavec-safe:owner-slot]}}
    Node c = **t;
    t = &(*t)->next;
    use(&c);
// expected-error@+1 {{'c.next' goes out of scope while it may still own its block [weavec-safe:owner-leak]}}
  }
  *t = NULL;
  return h;
}
Node *WEAVEC_OWNED leaves_loop(Node *WEAVEC_OWNED a, int *n) {
  Node *h = NULL, **t = &h;
  while (a) {
    *t = a;
// expected-error@+1 {{'a->next' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    a = a->next;
    t = &(*t)->next;
    if (++*n > 10)
      break;
  }
  if (*n > 20)
    *t = NULL;
// expected-error@+1 {{returning while 'a' may still own its block [weavec-safe:owner-leak]}}
  return h;
}
void list_not_ended(Node *WEAVEC_OWNED a, List *l) {
  while (a) {
    Node *n = a;
    a = a->next;
    if (l->tail)
// expected-error@+1 {{'n' is moved into 'l->tail->next' while 'n->next' was moved out of it and not assigned [weavec-safe:owner-moved]}}
      l->tail->next = n;
    else
// expected-error@+1 {{'n' is moved into 'l->head' while 'n->next' was moved out of it and not assigned [weavec-safe:owner-moved]}}
      l->head = n;
    l->tail = n;
  }
// expected-error@+1 {{'l->head->next' is left moved when 'list_not_ended' returns [weavec-safe:owner-moved]}}
}
void split_one(Node *WEAVEC_OWNED a, Node *WEAVEC_OWNED *t);
// expected-error@+1 {{'a' is moved to 'split_one' (argument 1) and passed to it again (argument 2) [weavec-safe:owner-moved]}}
void aliased(Node *WEAVEC_OWNED a) { split_one(a, &a->next); }
void cursor_behind(Node *WEAVEC_OWNED a, int c) {
  Node **y = &a->next;
  Node *h = NULL;
  Node **t = &h;
  while (c--) {
    if (!a)
      break;
    *t = a;
    t = &a->next;
// expected-error@+1 {{'a->next' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    a = a->next;
    y = t;
  }
  free(a);
// expected-error@+1 {{'y' points into what 'a' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  if (*y)
    use(*y);
  *t = NULL;
// expected-error@+1 {{'h->next' may still own its block when 'h' is released [weavec-safe:owner-leak]}}
  free(h);
}
void reads_released(Node *WEAVEC_OWNED a, int c) {
  Node *h = NULL;
  Node *y = a->next;
  if (c) {
    h = a;
    a = a->next;
    h->next = NULL;
    y = h;
  }
// expected-error@+1 {{'a->next->next' may still own its block when 'a->next' is released [weavec-safe:owner-leak]}}
  free(a->next);
  a->next = NULL;
// expected-error@+1 {{'y' points into what 'a->next' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  use(y);
  free(a);
  free(h);
}
void reads_after(Node *WEAVEC_OWNED a, Node *WEAVEC_OWNED *o, int c) {
  Node *y = a ? a->next : NULL;
  if (c && a) {
    Node *x = a;
    a = a->next;
    y = x;
    x->next = NULL;
    *o = x;
  }
  while (a) {
    Node *n = a->next;
    free(a);
    a = n;
  }
  if (y)
// expected-error@+1 {{'y' points into what 'a' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
    use(y);
}
void reads_taken(Node *WEAVEC_OWNED a, Node *WEAVEC_OWNED *t) {
  Node *x = NULL;
  while (a) {
    x = a->next;
    *t = a;
    t = &a->next;
    a = a->next;
    free(a);
    a = NULL;
  }
  *t = NULL;
  if (x)
// expected-error@+1 {{'x' points into what 'a->next' owned before it was moved into 'a' [weavec-safe:stale-borrow]}}
    use(x);
}
void past_the_node(Node *WEAVEC_OWNED a, Node *WEAVEC_OWNED *t) {
  while (a) {
// expected-error@+1 {{'t' points into what 'a->next' owned before it was moved into 'a' [weavec-safe:stale-borrow]}}
    *t = a;
    t = &a->next->next;
// expected-error@+1 {{'a->next' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    a = a->next;
    free(a);
    a = NULL;
  }
// expected-error@+1 {{'t' points into what 'a->next' owned before it was moved into 'a' [weavec-safe:stale-borrow]}}
  *t = NULL;
}
void cursor_moved_back(Node *WEAVEC_OWNED a, Node *WEAVEC_OWNED *t) {
  while (a) {
    Node **k = &a;
    *t = a;
// expected-error@+1 {{'*k' may be 'a', which was moved into '*t' [weavec-safe:owner-moved]}}
    t = &(*k)->next;
    a = a->next;
    t = k;
// expected-error@+1 {{'a->next' may still own its block when 'a' is released [weavec-safe:owner-leak]}}
    free(a);
    a = NULL;
  }
  *t = NULL;
}
void split_first(Node *WEAVEC_OWNED a, int k) {
  Node *t = a;
  while (t->next)
    t = t->next;
  Node *p = a;
  while (k--)
    if (p->next)
      p = p->next;
  Node *h = p->next;
  p->next = NULL;
  drop(h);
// expected-error@+1 {{'t' points into what 'h' owned before it was moved to 'drop' [weavec-safe:stale-borrow]}}
  use(t);
  drop(a);
}
void split_second(Node *WEAVEC_OWNED a, int k) {
  Node *t = a;
  while (t->next)
    t = t->next;
  Node *p = a;
  while (k--)
    if (p->next)
      p = p->next;
  Node *h = p->next;
  p->next = NULL;
  drop(a);
// expected-error@+1 {{'t' points into what 'a' owned before it was moved to 'drop' [weavec-safe:stale-borrow]}}
  use(t);
  drop(h);
}
void split_released(Node *WEAVEC_OWNED a, int k) {
  Node *t = a;
  while (t->next)
    t = t->next;
  Node *p = a;
  while (k--)
    if (p->next)
      p = p->next;
  drop(p->next);
  p->next = NULL;
// expected-error@+1 {{'t' points into what 'p->next' owned before it was moved to 'drop' [weavec-safe:stale-borrow]}}
  use(t);
  drop(a);
}
void split_thrice(Node *WEAVEC_OWNED a, int k) {
  Node *t = a;
  while (t->next)
    t = t->next;
  Node *p = a;
  while (k--)
    if (p->next)
      p = p->next;
  Node *h = p->next;
  p->next = NULL;
  Node *g = h;
  if (h) {
    g = h->next;
    h->next = NULL;
  }
  drop(g);
// expected-error@+1 {{'t' points into what 'a->next' owned before it was replaced [weavec-safe:stale-borrow]}}
  use(t);
  drop(a);
  drop(h);
}
void copy_after(List *l) {
  Node *cur = l->head, *last = l->head;
// expected-error@+1 {{'cur->next' may still own its block when 'cur' is released [weavec-safe:owner-leak]}}
  free(cur);
  l->head = NULL;
// expected-error@+1 {{'last' points into what 'l->head' owned before it was replaced [weavec-safe:stale-borrow]}}
  use(last);
}
void copied_late(List *l) {
  Node *WEAVEC_OWNED cur = l->head;
// expected-error@+1 {{'cur->next' may still own its block when 'cur' is released [weavec-safe:owner-leak]}}
  free(cur);
// expected-error@+1 {{'l->head' is used after it was moved into 'cur' [weavec-safe:owner-moved]}}
  Node *last = l->head;
  l->head = NULL;
  use(last);
}
void copied_when_moved_on(List *l, int c) {
  Node *WEAVEC_OWNED cur = l->head;
  if (c && cur) {
    Node *n = cur->next;
    cur->next = NULL;
    free(cur);
    cur = n;
  }
// expected-error@+1 {{'l->head' is used after it may have been moved into 'cur' [weavec-safe:owner-moved]}}
  Node *last = l->head;
  l->head = cur;
  use(last);
}
void one_of_two(Node *WEAVEC_OWNED a, Node *WEAVEC_OWNED b, int c,
                Node *WEAVEC_OWNED *t) {
  Node *x;
  x = c ? a : b;
  while (a) {
    *t = a;
    t = &a->next;
// expected-error@+1 {{'a->next' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    a = a->next;
// expected-error@+1 {{'x' points into what 'a->next' owned before it was moved into 'a' [weavec-safe:stale-borrow]}}
    if (x && x->next)
      use(x->next);
  }
  *t = b;
}
void link_of_two(Node *WEAVEC_OWNED a, Node *WEAVEC_OWNED b, int c,
                 Node *WEAVEC_OWNED *t) {
  Node **x = c ? &a->next : &b->next;
  while (a) {
    *t = a;
    t = &a->next;
// expected-error@+1 {{'a->next' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    a = a->next;
// expected-error@+1 {{'x' points into what 'a->next' owned before it was moved into 'a' [weavec-safe:stale-borrow]}}
    if (*x)
      use(*x);
  }
  *t = b;
}
void named_before(Node *WEAVEC_OWNED a, Node *WEAVEC_OWNED *t) {
  Node *x = NULL;
  while (a) {
    if (a->v)
      x = a;
    *t = a;
    t = &a->next;
// expected-error@+1 {{'a->next' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    a = a->next;
// expected-error@+1 {{'x' points into what 'a->next' owned before it was moved into 'a' [weavec-safe:stale-borrow]}}
    if (x && x->next)
      use(x->next);
  }
  *t = NULL;
}
void named_twice(Node *WEAVEC_OWNED a, Node *WEAVEC_OWNED *t) {
  Node *x = NULL;
  while (a) {
    Node *y;
    y = x = a;
    *t = a;
    t = &a->next;
// expected-error@+1 {{'a->next' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    a = a->next;
// expected-error@+1 {{'y' points into what 'a->next' owned before it was moved into 'a' [weavec-safe:stale-borrow]}}
    if (y->next)
      use(y->next);
  }
  *t = NULL;
}
void named_in_turn(Node *WEAVEC_OWNED a, Node *WEAVEC_OWNED *t) {
  while (a) {
    Node *y;
    y = a;
    Node *z = a->next;
// expected-error@+1 {{'a' is moved into '*t' while 'a->next' was moved out of it and not assigned [weavec-safe:owner-moved]}}
    *t = a;
    a = z;
    drop(a);
    a = NULL;
    if (y->next)
      use(y->next);
    t = &y->next;
  }
  *t = NULL;
}
void named_by_list(Node *WEAVEC_OWNED a, Node *WEAVEC_OWNED *t, List *l) {
  while (a) {
    l->tail = a;
    Node *z = a->next;
// expected-error@+1 {{'a' is moved into '*t' while 'a->next' was moved out of it and not assigned [weavec-safe:owner-moved]}}
    *t = a;
    t = &a->next;
    a = z;
    drop(a);
    a = NULL;
    if (l->tail->next)
      use(l->tail->next);
  }
  *t = NULL;
}
void named_by_array(Node *WEAVEC_OWNED a, Node *WEAVEC_OWNED *t) {
  Node *ar[2] = {0};
  while (a) {
    ar[0] = a;
    Node *z = a->next;
// expected-error@+1 {{'a' is moved into '*t' while 'a->next' was moved out of it and not assigned [weavec-safe:owner-moved]}}
    *t = a;
    t = &a->next;
    a = z;
    drop(a);
    a = NULL;
    if (ar[0]->next)
      use(ar[0]->next);
  }
  *t = NULL;
}
void named_by_pointer(Node *WEAVEC_OWNED a, Node *WEAVEC_OWNED *t) {
  Node *y, **py = &y;
  while (a) {
    *py = a;
    Node *z = a->next;
// expected-error@+1 {{'a' is moved into '*t' while 'a->next' was moved out of it and not assigned [weavec-safe:owner-moved]}}
    *t = a;
    t = &a->next;
    a = z;
    drop(a);
    a = NULL;
    if (y->next)
      use(y->next);
  }
  *t = NULL;
}
void named_by_struct(Node *WEAVEC_OWNED a, Node *WEAVEC_OWNED *t) {
  struct {
    Node *y;
  } s = {0};
  while (a) {
    s.y = a;
    Node *z = a->next;
// expected-error@+1 {{'a' is moved into '*t' while 'a->next' was moved out of it and not assigned [weavec-safe:owner-moved]}}
    *t = a;
    t = &a->next;
    a = z;
    drop(a);
    a = NULL;
    if (s.y->next)
      use(s.y->next);
  }
  *t = NULL;
}
