// What may stand between a pointer and its count (RFC 0042, amendment 51): a
// statement that one of the two can pass.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <setjmp.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
typedef struct I {
  char *WEAVEC_OWNED name;
  int w;
} I;
typedef struct V {
  I *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) a;
  size_t n, cap;
} V;
typedef struct W {
  int *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) a;
  int n, cap;
} W;
void program(void);
void see(const V *v);
// Between them: what cannot tell.
bool same1(V *v) {
  size_t cap = v->cap ? v->cap * 2 : 8;
  I *a = realloc(v->a, cap * sizeof *a);
  if (!a)
    return false;
  v->a = a;
  memset(v->a + v->n, 0, (cap - v->n) * sizeof *a);
  v->cap = cap;
  return true;
}
bool same2(V *v) {
  size_t cap = v->cap ? v->cap * 2 : 8;
  I *a = realloc(v->a, cap * sizeof *a);
  if (!a)
    return false;
  v->a = a;
  for (size_t i = v->n; i < cap; i++) {
    v->a[i].name = NULL;
    v->a[i].w = 0;
  }
  v->cap = cap;
  return true;
}
bool same3(W *v, int cap) {
  if (cap <= v->cap)
    return true;
  int *a = malloc((size_t)cap * sizeof *a);
  if (!a)
    return false;
  if (v->n)
    memcpy(a, v->a, (size_t)v->n * sizeof *a);
  int *old = v->a;
  v->a = a;
  free(old);
  for (int i = v->n; i < cap; i++)
    a[i] = -1;
  printf("%d\n", cap);
  v->cap = cap;
  return true;
}
void same4(V *to, V *from) {
  for (size_t i = 0; i < to->n; i++)
    free(to->a[i].name);
  free(to->a);
  to->a = from->a;
  to->n = from->n;
  from->a = NULL;
  from->n = 0;
  to->cap = from->cap;
  from->cap = 0;
}
bool same5(W *v, int cap) {
  int *a = calloc((size_t)cap, sizeof *a);
  if (!a)
    return false;
  free(v->a);
  v->cap = cap;
  for (int i = 0; i < cap; i++) {
    a[i] = i;
    if (i == 7)
      break;
  }
  v->n = 0;
  v->a = a;
  return true;
}
// What can.
bool differs1(V *v, size_t cap) {
  I *a = calloc(cap, sizeof *a);
  if (!a)
    return false;
// expected-error@+1 {{the elements of 'v->a' may still own blocks when 'v->a' is released: 'v->a[i].name' [weavec-safe:owner-leak]}}
  free(v->a);
  v->a = a;
  program();
// expected-error@+1 {{'cap' bounds 'a' and is assigned without it [weavec-safe:counted-pair]}}
  v->cap = cap;
  return true;
}
bool differs2(V *v, size_t cap) {
  I *a = calloc(cap, sizeof *a);
  if (!a)
    return false;
// expected-error@+1 {{the elements of 'v->a' may still own blocks when 'v->a' is released: 'v->a[i].name' [weavec-safe:owner-leak]}}
  free(v->a);
  v->a = a;
  see(v);
// expected-error@+1 {{'cap' bounds 'a' and is assigned without it [weavec-safe:counted-pair]}}
  v->cap = cap;
  return true;
}
bool differs3(V *v, size_t cap) {
  I *a = calloc(cap, sizeof *a);
  if (!a)
    return false;
// expected-error@+1 {{the elements of 'v->a' may still own blocks when 'v->a' is released: 'v->a[i].name' [weavec-safe:owner-leak]}}
  free(v->a);
  v->a = a;
  cap++;
  v->cap = cap;
  return true;
}
bool differs4(V *v, size_t cap) {
  I *a = calloc(cap, sizeof *a);
  if (!a)
    return false;
// expected-error@+1 {{the elements of 'v->a' may still own blocks when 'v->a' is released: 'v->a[i].name' [weavec-safe:owner-leak]}}
  free(v->a);
  v->a = a;
  if (cap > 9)
    return false;
// expected-error@+1 {{'cap' bounds 'a' and is assigned without it [weavec-safe:counted-pair]}}
  v->cap = cap;
  return true;
}
bool differs5(V *v, size_t cap) {
  I *a = calloc(cap, sizeof *a);
  if (!a)
    return false;
// expected-error@+1 {{the elements of 'v->a' may still own blocks when 'v->a' is released: 'v->a[i].name' [weavec-safe:owner-leak]}}
  free(v->a);
  v->a = a;
  printf("%zu", v->cap);
  v->cap = cap;
  return true;
}
bool differs6(V *v, V *w, size_t cap) {
  I *a = calloc(cap, sizeof *a);
  if (!a)
    return false;
  free(v->a);
  v->a = a;
  v = w;
// expected-error@+1 {{'cap' bounds 'a' and is assigned without it [weavec-safe:counted-pair]}}
  v->cap = cap;
  return true;
}
bool differs7(V *v, size_t cap) {
  I *a = calloc(cap, sizeof *a);
  if (!a)
    return false;
// expected-error@+1 {{the elements of 'v->a' may still own blocks when 'v->a' is released: 'v->a[i].name' [weavec-safe:owner-leak]}}
  free(v->a);
  v->a = a;
// expected-error@+1 {{'v->a' is cleared while it may still own its block [weavec-safe:owner-leak]}}
  memset(v, 0, sizeof *v);
// expected-error@+1 {{'cap' bounds 'a' and is assigned without it [weavec-safe:counted-pair]}}
  v->cap = cap;
  return true;
}
bool differs8(V *v, size_t cap) {
  size_t *at = &cap;
  I *a = calloc(cap, sizeof *a);
  if (!a)
    return false;
// expected-error@+1 {{the elements of 'v->a' may still own blocks when 'v->a' is released: 'v->a[i].name' [weavec-safe:owner-leak]}}
  free(v->a);
  v->a = a;
  *at = 1;
  v->cap = cap;
  return true;
}
bool differs9(V *v, size_t cap, V x) {
  I *a = calloc(cap, sizeof *a);
  if (!a)
// expected-error@+1 {{returning while 'x.a' may still own its block [weavec-safe:owner-leak]}}
    return false;
// expected-error@+1 {{the elements of 'v->a' may still own blocks when 'v->a' is released: 'v->a[i].name' [weavec-safe:owner-leak]}}
  free(v->a);
  v->a = a;
// expected-error@+1 {{'v->a' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  *v = (V){0};
  v->cap = cap;
// expected-error@+1 {{returning while 'x.a' may still own its block [weavec-safe:owner-leak]}}
  return true;
}
bool same6(V *v) {
  size_t cap = v->cap * 2 + 4;
  I *a = realloc(v->a, cap * sizeof *a);
  if (!a)
    return false;
  v->a = a;
  for (size_t i = v->cap; i < cap; i++)
    a[i] = (I){0};
  v->cap = cap;
  return true;
}
