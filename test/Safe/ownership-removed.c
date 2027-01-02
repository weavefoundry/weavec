// RFC 0043 amendment 138: an element that is taken out of an array that has a
// count, whose place the last element takes unless it is the last one, by the
// tests that say which.
// RUN: %weavec_cc -fsyntax-only -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
WEAVEC_SAFE_FILE

struct item {
  int v;
};
struct pa {
  struct item * WEAVEC_OWNED * WEAVEC_COUNTED_BY(cap) WEAVEC_OWNED a;
  size_t cap;
  size_t n;
};
struct names {
  char *WEAVEC_OWNED *WEAVEC_COUNTED_BY(cap) WEAVEC_OWNED a;
  size_t cap;
  size_t n;
};
void sift(struct pa *l, size_t i);
int allowed(const struct item *it);

struct item *WEAVEC_OWNED p1(struct pa *l) {
  if (l->n == 0)
    return NULL;
  struct item *top = l->a[0];
  struct item *last = l->a[--l->n];
  l->a[0] = last;
  sift(l, 0);
  return top;
}
struct item *WEAVEC_OWNED p2(struct pa *l) {
  if (l->n == 0)
    return NULL;
  struct item *top = l->a[0];
  l->a[0] = l->a[--l->n];
  sift(l, 0);
  return top;
}
struct item *WEAVEC_OWNED p3(struct pa *l) {
  if (l->n == 0)
    return NULL;
  struct item *top = l->a[0];
  l->n--;
  if (l->n > 0) {
    l->a[0] = l->a[l->n];
    sift(l, 0);
  }
  return top;
}
struct item *WEAVEC_OWNED p4(struct pa *l) {
  if (l->n == 0)
    return NULL;
  struct item *top = l->a[0];
  if (--l->n > 0) {
    l->a[0] = l->a[l->n];
    sift(l, 0);
  }
  return top;
}
struct item *WEAVEC_OWNED p5(struct pa *l) {
  if (l->n == 0)
    return NULL;
  struct item *top = l->a[0];
  struct item *last = l->a[--l->n];
  if (l->n > 0) {
    l->a[0] = last;
    sift(l, 0);
  }
  return top;
}
struct item *WEAVEC_OWNED p6(struct pa *l) {
  if (l->n == 0)
    return NULL;
  struct item *top = l->a[0];
  struct item *last = l->a[--l->n];
  if (l->n) {
    l->a[0] = last;
    sift(l, 0);
  }
  return top;
}
struct item *WEAVEC_OWNED p7(struct pa *l, size_t i) {
  if (i >= l->n)
    return NULL;
  struct item *it = l->a[i];
  l->n--;
  if (i != l->n) {
    l->a[i] = l->a[l->n];
    sift(l, i);
  }
  return it;
}
struct item *WEAVEC_OWNED p8(struct pa *l, size_t i) {
  if (i >= l->n)
    return NULL;
  struct item *it = l->a[i];
  struct item *last = l->a[--l->n];
  if (i < l->n) {
    l->a[i] = last;
    sift(l, i);
  }
  return it;
}
struct item *WEAVEC_OWNED p10(struct pa *l, size_t i) {
  size_t last = l->n - 1;
  struct item *it = l->a[i];
  if (i != last)
    l->a[i] = l->a[last];
  l->a[last] = NULL;
  l->n = last;
  return it;
}

void ok1(struct names *l, size_t i) {
  char *last = l->a[--l->n];
  if (i == l->n) {
    free(last);
    return;
  }
  free(l->a[i]);
  l->a[i] = last;
}
void ok2(struct names *l, size_t i) {
  l->n--;
  char *last = l->a[l->n];
  if (i != l->n) {
    free(l->a[i]);
    l->a[i] = last;
  } else {
    free(last);
  }
}
void ok3(struct names *l, size_t i) {
  if (i >= l->n)
    return;
  char *last = l->a[--l->n];
  if (i >= l->n) {
    free(last);
  } else {
    free(l->a[i]);
    l->a[i] = last;
  }
}
void bad1(struct names *l, size_t i) {
  // expected-error@+1 {{'l->a[--l->n]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  char *last = l->a[--l->n];
  free(l->a[i]);
  l->a[i] = last;
}
void bad2(struct names *l, size_t i) {
  // expected-error@+1 {{'l->a[--l->n]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  char *last = l->a[--l->n];
  if (i <= l->n) {
    free(l->a[i]);
    l->a[i] = last;
  } else
    free(last);
}
void bad3(struct names *l, size_t i) {
  // expected-error@+1 {{'l->a[--l->n]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  char *last = l->a[--l->n];
  if (i < l->n) {
    i++;
    free(l->a[i]);
    l->a[i] = last;
  } else
    free(last);
}
void bad4(struct names *l, size_t i) {
  // expected-error@+1 {{'l->a[--l->n]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  char *last = l->a[--l->n];
  if (i < l->n || i > 7) {
    free(l->a[i]);
    l->a[i] = last;
  } else
    free(last);
}
// (What the test says is not that the element is the last one.)
struct item *WEAVEC_OWNED q1(struct pa *l, size_t i) {
  struct item *it = l->a[i];
  l->n--;
  if (i > 0)
    l->a[i] = l->a[l->n];
  // expected-error@+1 {{'it' owns its block on some paths that lead here and only borrows one on others [weavec-safe:owner-moved]}}
  return it;
}
struct item *WEAVEC_OWNED q2(struct pa *l, size_t i) {
  struct item *it = l->a[i];
  if (i < l->n)
    l->a[i] = l->a[l->n - 1];
  l->n--;
  // expected-error@+1 {{'it' owns its block on some paths that lead here and only borrows one on others [weavec-safe:owner-moved]}}
  return it;
}
struct item *WEAVEC_OWNED q3(struct pa *l, size_t i) {
  struct item *it = l->a[i];
  l->n--;
  if (i < l->n && i > 3)
    l->a[i] = l->a[l->n];
  // expected-error@+1 {{'it' owns its block on some paths that lead here and only borrows one on others [weavec-safe:owner-moved]}}
  return it;
}
// (It is read in between.)
struct item *WEAVEC_OWNED q4(struct pa *l, size_t i) {
  struct item *it = l->a[i];
  l->n--;
  sift(l, i);
  if (i < l->n)
    l->a[i] = l->a[l->n];
  // expected-error@+2 {{'it' was taken from 'l' before the call to 'sift', which may release or replace what 'l' owns [weavec-safe:stale-borrow]}}
  // expected-error@+1 {{'it' is given up while 'l->a[i]' still owns its block [weavec-safe:owner-moved]}}
  return it;
}
// (The local of the last element is used where it is the other's.)
struct item *WEAVEC_OWNED q6(struct pa *l, size_t i) {
  struct item *it = l->a[i];
  struct item *last = l->a[--l->n];
  if (i < l->n)
    l->a[i] = last;
  else
    free(last);
  // expected-error@+2 {{'it' points into what 'l->a[...]' owned before it was moved into 'last' [weavec-safe:stale-borrow]}}
  // expected-error@+1 {{'it' is given up while 'l->a[i]' still owns its block [weavec-safe:owner-moved]}}
  return it;
}
struct item *WEAVEC_OWNED q7(struct pa *l, size_t i) {
  struct item *it = l->a[i];
  struct item *last = l->a[--l->n];
  i++;
  if (i < l->n)
    l->a[i] = last;
  // expected-error@+1 {{returning while 'last' may still own its block, when 'i < l->n' is false [weavec-safe:owner-leak]}}
  return it;
}
