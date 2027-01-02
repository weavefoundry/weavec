// A node that is taken out of a list, and freed, through a second local that
// names it (RFC 0043, amendment 318).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
typedef struct N {
  struct N *WEAVEC_OWNED next;
  int v;
} N;
typedef struct L {
  N *WEAVEC_OWNED head;
  N *tail;
  int n;
} L;
void d1(L *l, int v) {
  N *cur = l->head, *prev = NULL;
  while (cur) {
    if (cur->v == v) {
      N *gone = cur;
      if (prev)
        prev->next = cur->next;
      else
        l->head = cur->next;
      free(gone);
      return;
    }
    prev = cur;
    cur = cur->next;
  }
}
void d2(L *l, int v) {
  N *cur = l->head, *prev = NULL;
  while (cur) {
    if (cur->v == v) {
      N *gone = cur;
      if (prev)
        prev->next = gone->next;
      else
        l->head = gone->next;
      free(gone);
      return;
    }
    prev = cur;
    cur = cur->next;
  }
}
void d3(L *l, int v) {
  N *cur = l->head, *prev = NULL;
  while (cur) {
    if (cur->v == v) {
      N *gone = cur;
      if (prev)
        prev->next = cur->next;
      else
        l->head = cur->next;
      cur = cur->next;
      free(gone);
      continue;
    }
    prev = cur;
    cur = cur->next;
  }
}
void d4(L *l, int v) {
  N *cur = l->head;
  if (cur && cur->v == v) {
    N *gone = cur;
    l->head = cur->next;
    free(gone);
    return;
  }
  while (cur && cur->next) {
    if (cur->next->v == v) {
      N *gone = cur->next;
      cur->next = gone->next;
      free(gone);
      return;
    }
    cur = cur->next;
  }
}
void d5(L *l) {
  N *n = l->head;
  if (!n)
    return;
  N *first = n;
  l->head = first->next;
  free(first);
}
void d6(L *l) {
  N *n = l->head;
  if (!n)
    return;
  N *first = n;
  l->head = n->next;
  free(first);
}
void d8(L *l) {
  N *n = l->head;
  N *gone;
  while (n != NULL) {
    gone = n;
    l->head = n->next;
    n = l->head;
    free(gone);
  }
}
int b1(L *l) {
  N *n = l->head;
  if (!n)
    return 0;
  N *g = n;
  l->head = n->next;
  free(g);
// expected-error@+1 {{'n' points into what 'g' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  return n->v;
}
int b2(L *l) {
  N *n = l->head;
  if (!n)
    return 0;
  N *g = n;
  l->head = g->next;
  free(g);
// expected-error@+1 {{'n' points into what 'g' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  return n->v;
}
void b3(L *l) {
  N *n = l->head;
  if (!n)
    return;
  N *g = n;
// expected-error@+1 {{'l->head' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  l->head = n->next;
// expected-error@+2 {{'g' points into what 'l->head' owned before it was replaced [weavec-safe:stale-borrow]}}
// expected-error@+1 {{'g' is given up and only borrows 'n' [weavec-safe:owner-source]}}
  free(g);
// expected-error@+2 {{'n' points into what 'l->head' owned before it was replaced [weavec-safe:stale-borrow]}}
// expected-error@+1 {{'n' is given up while 'l->head' still owns its block [weavec-safe:owner-moved]}}
  free(n);
}
void b4(L *l) {
  N *n = l->head;
  if (!n)
    return;
  N *g = n;
// expected-error@+1 {{'g' is given up and only borrows 'n' [weavec-safe:owner-source]}}
  free(g);
}
void b5(L *l) {
  N *n = l->head;
  if (!n)
    return;
  N *g = n;
  l->head = NULL;
// expected-error@+1 {{'g->next' may still own its block when 'g' is released [weavec-safe:owner-leak]}}
  free(g);
}
void b6(L *l) {
  N *n = l->head;
  if (!n)
    return;
  N *g = n;
  n = n->next;
  free(g);
// expected-error@+1 {{'g' is used after it was released by 'free' [weavec-safe:owner-moved]}}
  l->head = g;
// expected-error@+1 {{'n' goes out of scope while it may still own its block [weavec-safe:owner-leak]}}
}
void b7(L *l) {
  N *n = l->head;
  if (!n)
    return;
  N *g = n;
  n = n->next;
// expected-error@+2 {{'n' is given up while 'n->next' still owns its block [weavec-safe:owner-moved]}}
// expected-error@+1 {{'l->head' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  l->head = n;
// expected-error@+2 {{'n' points into what 'l->head' owned before it was replaced [weavec-safe:stale-borrow]}}
// expected-error@+1 {{'n' is given up while 'n->next' still owns its block [weavec-safe:owner-moved]}}
  free(n);
}
int b8(L *l) {
  N *n = l->head;
  if (!n)
    return 0;
  N *g = n;
  n = n->next;
  l->head = n;
  free(g);
  return n ? n->v : 0;
}
int b9(L *l, int v) {
  N *n = l->head, *p = NULL;
  while (n && n->v != v) {
    p = n;
    n = n->next;
  }
  if (!n)
    return 0;
  N *g = n;
  if (p)
    p->next = n->next;
  else
    l->head = n->next;
  free(g);
// expected-error@+1 {{'n' points into what 'g' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  return n->v;
}
typedef struct M {
  struct M *WEAVEC_OWNED next;
  char *WEAVEC_OWNED name;
  int v;
} M;
typedef struct K {
  M *WEAVEC_OWNED head;
  M *tail;
  int n;
} K;
void c1(M *WEAVEC_OWNED n) {
  while (n) {
    free(n->name);
    M *old = n;
    n = n->next;
    free(old);
  }
}
void c2(K *l) {
  M *n = l->head;
  while (n) {
    free(n->name);
    M *old = n;
    n = n->next;
    free(old);
  }
  l->head = NULL;
}
void c3(K *l) {
  while (l->head) {
    free(l->head->name);
    M *old = l->head;
    l->head = old->next;
    free(old);
  }
}
void c6(K *l) {
  M *n = l->head;
  if (!n)
    return;
  free(n->name);
  M *old = n;
  l->head = n->next;
  free(old);
}
void c7(K *l) {
  M *n, *t;
  for (n = l->head; n;) {
    free(n->name);
    t = n;
    n = n->next;
    free(t);
  }
  l->head = l->tail = NULL;
}
char *WEAVEC_OWNED c8(M *WEAVEC_OWNED n) {
  char *s = n->name;
  M *old = n;
  free(old);
  return s;
}
void bad1(M *WEAVEC_OWNED n) {
  free(n->name);
  M *p = n;
// expected-error@+1 {{'p->name' is used after it was released by 'free' [weavec-safe:owner-moved]}}
  free(p->name);
  free(p);
}
M *WEAVEC_OWNED bad2(M *WEAVEC_OWNED n) {
  free(n->name);
// expected-error@+1 {{'n' is returned while 'n->name' was moved out of it and not assigned [weavec-safe:owner-moved]}}
  M *p = n;
  return p;
}
void bad3(K *l, M *WEAVEC_OWNED n) {
  free(n->name);
  M *p = n;
  p->next = l->head;
// expected-error@+1 {{'p' is moved into 'l->head' while 'p->name' was moved out of it and not assigned [weavec-safe:owner-moved]}}
  l->head = p;
// expected-error@+1 {{'l->head->name' is left moved when 'bad3' returns [weavec-safe:owner-moved]}}
}
void bad4(M *WEAVEC_OWNED n) {
  free(n->name);
  M *p = n;
  free(p);
}
