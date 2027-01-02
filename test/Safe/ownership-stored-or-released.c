// A function that releases what it is given in one case, and stores it in the
// other, where it lets a table of pointers grow: what the caller borrows from
// the rest stays (RFC 0043, amendment 266).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdbool.h>
#include <stdlib.h>
#include <weavec.h>
typedef struct T {
  int id;
  bool voided;
  char *WEAVEC_OWNED memo;
  struct T *WEAVEC_OWNED next;
} T;
typedef struct A {
  T **WEAVEC_OWNED h;
  size_t n;
} A;
typedef struct {
  T *WEAVEC_OWNED first, *last;
  int n;
  A *WEAVEC_OWNED a;
} B;
static T *find(B *b, int id) {
  for (T *t = b->first; t; t = t->next)
    if (t->id == id)
      return t;
  return NULL;
}
static void tfree(T *WEAVEC_OWNED t) {
  if (t) {
    if (t->next)
      abort();
    free(t->memo);
    free(t);
  }
}
static void remember(A *a, T *WEAVEC_ESCAPES t) {
  if (a->n && a->h[a->n - 1] == t)
    return;
  T **WEAVEC_COUNTED_BY(a->n + 1) h = realloc(a->h, (a->n + 1) * sizeof *h);
  if (!h)
    abort();
  a->h = h;
  a->h[a->n++] = t;
}
static bool post1(B *b, T *WEAVEC_OWNED t) {
  if (t->id < 0) {
    tfree(t);
    return false;
  }
  if (b->last)
    b->last->next = t;
  else
    b->first = t;
  b->last = t;
  return true;
}
static bool post2(B *b, T *WEAVEC_OWNED t) {
  if (t->id < 0) {
    tfree(t);
    return false;
  }
  remember(b->a, t);
  if (b->last)
    b->last->next = t;
  else
    b->first = t;
  b->last = t;
  return true;
}
static bool post3(B *b, T *WEAVEC_OWNED t) {
  if (t->id < 0) {
    tfree(t);
    return false;
  }
  t->id = ++b->n;
  if (b->last)
    b->last->next = t;
  else
    b->first = t;
  b->last = t;
  return true;
}
static T *WEAVEC_OWNED mk(void) {
  T *t = calloc(1, sizeof *t);
  if (!t)
    abort();
  return t;
}
static bool post4(B *b, T *WEAVEC_OWNED t) {
  if (t->id < 0) {
    tfree(t);
    return false;
  }
  T *old = b->first;
  if (old) {
    b->first = old->next;
    old->next = NULL;
    if (b->last == old)
      b->last = NULL;
    tfree(old);
  }
  if (b->last)
    b->last->next = t;
  else
    b->first = t;
  b->last = t;
  return true;
}
static bool post5(B *b, T *WEAVEC_OWNED t) {
  if (t->id < 0) {
    tfree(t);
    return false;
  }
  if (b->first) {
    free(b->first->memo);
    b->first->memo = NULL;
  }
  if (b->last)
    b->last->next = t;
  else
    b->first = t;
  b->last = t;
  return true;
}
static void a1(B *b) {
  T *t = find(b, 1);
  if (!t)
    return;
  post1(b, mk());
  t->voided = true;
}
static void a2(B *b) {
  T *t = find(b, 1);
  if (!t)
    return;
  post2(b, mk());
  t->voided = true;
}
static void a3(B *b) {
  T *t = find(b, 1);
  if (!t)
    return;
  post3(b, mk());
  t->voided = true;
}
static void a4(B *b) {
  T *t = find(b, 1);
  if (!t)
    return;
  T *x = mk();
  x->id = 4;
  post1(b, x);
  t->voided = true;
}
static void a5(B *b) {
  T *t = find(b, 1);
  if (!t)
    return;
  T *x = mk();
  x->id = 4;
  post2(b, x);
  t->voided = true;
}
static void a6(B *b) {
  T *t = find(b, 1);
  if (!t)
    return;
  T *x = mk();
  x->id = 4;
  if (!post2(b, x))
    return;
  t->voided = true;
}
static void a7(B *b) {
  T *t = find(b, 1);
  if (!t)
    return;
  T *x = mk();
  x->id = t->id;
  if (!post1(b, x))
    return;
  t->voided = true;
}
static void b1(B *b) {
  T *t = find(b, 1);
  if (!t)
    return;
  post4(b, mk());
// expected-error@+1 {{'t' was taken from 'b' before the call to 'post4', which may release or replace what 'b' owns [weavec-safe:stale-borrow]}}
  t->voided = true;
}
static void b2(B *b) {
  T *t = find(b, 1);
  if (!t || !t->memo)
    return;
  char *memo = t->memo;
  post5(b, mk());
// expected-error@+1 {{'memo' was taken from 'b' before the call to 'post5', which may release or replace what 'b' owns [weavec-safe:stale-borrow]}}
  memo[0] = 0;
}
static void b3(B *b) {
  if (!b->a || !b->a->n)
    return;
  T **slot = &b->a->h[0];
  post2(b, mk());
// expected-error@+1 {{'slot' was taken from 'b' before the call to 'post2', which may release or replace what 'b' owns [weavec-safe:stale-borrow]}}
  *slot = NULL;
}
static void c1(B *b) {
  T *t = find(b, 1);
  if (!t || !t->memo)
    return;
  char *memo = t->memo;
  post2(b, mk());
  memo[0] = 0;
}
void run(B *b) {
  a1(b);
  a2(b);
  a3(b);
  a4(b);
  a5(b);
  a6(b);
  a7(b);
  b1(b);
  b2(b);
  b3(b);
  c1(b);
}
