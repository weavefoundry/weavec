// RFC 0043, amendment 317: the operations of a linked list, each with its
// statements in the orders that programs write them in, with locals for the
// neighbors or without. At the end, operations that leave a node with two
// owners or with none.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
typedef struct N {
  struct N *WEAVEC_OWNED next;
  struct N *prev;
  int v;
} N;
typedef struct L {
  N *WEAVEC_OWNED head;
  N *tail;
  int n;
} L;
void push_front(L *l, N *WEAVEC_OWNED n) {
  n->prev = NULL;
  n->next = l->head;
  N *old = l->head;
  if (old)
    old->prev = n;
  else
    l->tail = n;
  l->head = n;
}
void push_front2(L *l, N *WEAVEC_OWNED n) {
  N *old = l->head;
  n->prev = NULL;
  n->next = old;
  if (old)
    old->prev = n;
  else
    l->tail = n;
  l->head = n;
}
void push_back(L *l, N *WEAVEC_OWNED n) {
  N *last = l->tail;
  n->prev = last;
  n->next = NULL;
  if (last)
    last->next = n;
  else
    l->head = n;
  l->tail = n;
}
void pop_back(L *l) {
  N *j = l->tail;
  if (!j)
    return;
  l->tail = j->prev;
  N *t = l->tail;
  if (t)
    t->next = NULL;
  else
    l->head = NULL;
  free(j);
}
void pop_back2(L *l) {
  N *j = l->tail;
  if (!j)
    return;
  N *t = j->prev;
  l->tail = t;
  if (t)
    t->next = NULL;
  else
    l->head = NULL;
  free(j);
}
void insert_after(L *l, N *WEAVEC_ESCAPES p, N *WEAVEC_OWNED n) {
  N *after = p->next;
  n->next = after;
  n->prev = p;
  if (after)
    after->prev = n;
  else
    l->tail = n;
  p->next = n;
}
void insert_after2(L *l, N *WEAVEC_ESCAPES p, N *WEAVEC_OWNED n) {
  n->next = p->next;
  n->prev = p;
  p->next = n;
  N *after = n->next;
  if (after)
    after->prev = n;
  else
    l->tail = n;
}
void insert_before(L *l, N *WEAVEC_ESCAPES at, N *WEAVEC_OWNED c) {
  N *prev = at->prev;
  c->prev = prev;
  if (prev) {
    c->next = prev->next;
    prev->next = c;
  } else {
    c->next = l->head;
    l->head = c;
  }
  at->prev = c;
}
void insert_before2(L *l, N *WEAVEC_ESCAPES at, N *WEAVEC_OWNED c) {
  N *prev = at->prev;
  c->prev = prev;
  c->next = prev ? prev->next : l->head;
  if (prev)
    prev->next = c;
  else
    l->head = c;
  at->prev = c;
}
void del(L *l, N *n) {
  N *prev = n->prev, *next = n->next;
  if (next)
    next->prev = prev;
  else
    l->tail = prev;
  if (prev)
    prev->next = next;
  else
    l->head = next;
  free(n);
}
void del2(L *l, N *n) {
  N *prev = n->prev, *next = n->next;
  if (prev)
    prev->next = next;
  else
    l->head = next;
  if (next)
    next->prev = prev;
  else
    l->tail = prev;
  free(n);
}
void move_front(L *l, N *WEAVEC_ESCAPES j) {
  if (j == l->head)
    return;
  N *prev = j->prev, *next = j->next, *first = l->head;
  prev->next = next;
  if (next)
    next->prev = prev;
  else
    l->tail = prev;
  j->prev = NULL;
  j->next = first;
  first->prev = j;
  l->head = j;
}
void move_last_front(L *q) {
  N *j = q->tail;
  if (!j || j == q->head)
    return;
  N *p = j->prev;
  p->next = NULL;
  q->tail = p;
  j->prev = NULL;
  N *h = q->head;
  j->next = h;
  h->prev = j;
  q->head = j;
}
void rev(L *l) {
  N *prev = NULL, *cur = l->head;
  l->tail = cur;
  while (cur) {
    N *next = cur->next;
    cur->next = prev;
    cur->prev = next;
    prev = cur;
    cur = next;
  }
  l->head = prev;
}
N *WEAVEC_OWNED popb(L *l) {
  N *j = l->tail;
  if (!j)
    return NULL;
  l->tail = j->prev;
  N *t = l->tail;
  if (t)
    t->next = NULL;
  else
    l->head = NULL;
  return j;
}
N *WEAVEC_OWNED popf(L *l) {
  N *j = l->head;
  if (!j)
    return NULL;
  l->head = j->next;
  N *h = l->head;
  if (h)
    h->prev = NULL;
  else
    l->tail = NULL;
  j->next = NULL;
  return j;
}
N *WEAVEC_OWNED popf2(L *l) {
  N *j = l->head;
  if (!j)
    return NULL;
  N *h = j->next;
  if (h)
    h->prev = NULL;
  else
    l->tail = NULL;
  l->head = h;
  j->next = NULL;
  return j;
}
N *WEAVEC_OWNED popf3(L *l) {
  N *j = l->head;
  if (!j)
    return NULL;
  N *h = j->next;
  j->next = NULL;
  if (h)
    h->prev = NULL;
  else
    l->tail = NULL;
  l->head = h;
  return j;
}
N *WEAVEC_OWNED popf4(L *l) {
  N *j = l->head;
  if (!j)
    return NULL;
  l->head = j->next;
  j->next = NULL;
  N *h = l->head;
  if (!h)
    l->tail = NULL;
  else
    h->prev = NULL;
  return j;
}
void splice(L *a, L *b) {
  N *h = b->head;
  if (!h)
    return;
  N *t = a->tail;
  h->prev = t;
  if (t)
    t->next = h;
  else
    a->head = h;
  a->tail = b->tail;
  b->head = NULL;
  b->tail = NULL;
}
void splice2(L *a, L *b) {
  N *t = a->tail, *h = b->head;
  if (!h)
    return;
  if (!t) {
    a->head = h;
    a->tail = b->tail;
  } else {
    t->next = h;
    h->prev = t;
    a->tail = b->tail;
  }
  b->head = b->tail = NULL;
}
void swapnext(L *l, N *WEAVEC_ESCAPES a) { // a b -> b a
  N *b = a->next, *p = a->prev;
  if (!b)
    return;
  N *n = b->next;
  a->next = n;
  if (n)
    n->prev = a;
  else
    l->tail = a;
  b->next = a;
  a->prev = b;
  b->prev = p;
  if (p)
    p->next = b;
  else
    l->head = b;
}
void insert_sorted(L *l, N *WEAVEC_OWNED n) {
  N *at = l->head;
  while (at && at->v < n->v)
    at = at->next;
  if (!at) {
    N *t = l->tail;
    n->prev = t;
    n->next = NULL;
    if (t)
      t->next = n;
    else
      l->head = n;
    l->tail = n;
    return;
  }
  N *p = at->prev;
  n->next = at;
  n->prev = p;
  if (p)
    p->next = n;
  else
    l->head = n;
  at->prev = n;
}
void insert_sorted2(L *l, N *WEAVEC_OWNED n) {
  N *at = l->head, *p = NULL;
  while (at && at->v < n->v) {
    p = at;
    at = at->next;
  }
  n->next = at;
  n->prev = p;
  if (at)
    at->prev = n;
  else
    l->tail = n;
  if (p)
    p->next = n;
  else
    l->head = n;
}
void remove_if(L *l, int v) {
  N *at = l->head;
  while (at) {
    N *next = at->next, *prev = at->prev;
    if (at->v == v) {
      if (prev)
        prev->next = next;
      else
        l->head = next;
      if (next)
        next->prev = prev;
      else
        l->tail = prev;
      free(at);
      l->n--;
    }
    at = next;
  }
}
void clear(L *l) {
  N *at = l->head;
  while (at) {
    N *next = at->next;
    free(at);
    at = next;
  }
  l->head = l->tail = NULL;
}
void m1(L *l, N *WEAVEC_ESCAPES n) {
  if (n == l->head)
    return;
  N *p = n->prev, *at = n->next, *h = l->head;
  p->next = at;
  if (at)
    at->prev = p;
  else
    l->tail = p;
  n->next = h;
  n->prev = NULL;
  h->prev = n;
  l->head = n;
}
void m2(L *l, N *WEAVEC_ESCAPES n) {
  if (n == l->head)
    return;
  N *p = n->prev, *at = n->next, *h = l->head;
  p->next = at;
  n->next = h;
  l->head = n;
}
void m3(L *l, N *WEAVEC_ESCAPES n) {
  if (n == l->head)
    return;
  N *p = n->prev, *at = n->next, *h = l->head;
  p->next = at;
  n->next = h;
  h->prev = n;
  l->head = n;
}
void m4(L *l, N *WEAVEC_ESCAPES n) {
  if (n == l->head)
    return;
  N *p = n->prev, *at = n->next, *h = l->head;
  p->next = at;
  if (at)
    at->prev = p;
  else
    l->tail = p;
  n->next = h;
  l->head = n;
}
void m5(L *l, N *WEAVEC_ESCAPES n) {
  if (n == l->head)
    return;
  N *p = n->prev, *at = n->next;
  p->next = at;
  if (at)
    at->prev = p;
  else
    l->tail = p;
  N *h = l->head;
  n->next = h;
  h->prev = n;
  l->head = n;
}

// What goes wrong in each of these is that one node has two owners, or none.
void bad_move_kept(L *l, N *WEAVEC_ESCAPES n) {
  if (n == l->head)
    return;
  N *p = n->prev, *at = n->next, *h = l->head;
  if (at)
    at->prev = p;
  else
    l->tail = p;
  n->next = h;
  h->prev = n;
// expected-error@+1 {{'l->head' is an owner and 'n' is borrowed for this call [weavec-safe:owner-source]}}
  l->head = n;
}
void bad_move_lost(L *l, N *WEAVEC_ESCAPES n) {
  if (n == l->head)
    return;
  N *p = n->prev, *at = n->next;
  p->next = at;
  n->next = NULL;
// expected-error@+1 {{'l->head' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  l->head = n;
}
void bad_sorted(L *l, N *WEAVEC_OWNED n) {
  N *at = l->head, *p = NULL;
  while (at && at->v < n->v) {
    p = at;
    at = at->next;
  }
  n->prev = p;
  n->next = NULL;
  if (at)
    at->prev = n;
  else
    l->tail = n;
  if (p)
    p->next = n;
  else
// expected-error@+1 {{'l->head' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
    l->head = n;
}
void bad_del(L *l, N *n) {
  N *prev = n->prev, *next = n->next;
  if (next)
    next->prev = prev;
  else
    l->tail = prev;
  if (prev)
    prev->next = NULL;
  else
    l->head = NULL;
// expected-error@+1 {{'n->next' may still own its block when 'n' is released [weavec-safe:owner-leak]}}
  free(n);
}
void bad_after(L *l, N *WEAVEC_ESCAPES p, N *WEAVEC_OWNED n) {
  N *after = p->next;
  n->next = after;
  n->prev = p;
  if (after)
    after->prev = n;
  else
    l->tail = n;
// expected-error@+2 {{returning while 'n' may still own its block [weavec-safe:owner-leak]}}
// expected-error@+1 {{'p->next' is left moved when 'bad_after' returns [weavec-safe:owner-moved]}}
}
