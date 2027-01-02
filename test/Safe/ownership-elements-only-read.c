// RFC 0043 amendment 329: a function that only reads the owners in an array.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
typedef struct {
  char *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) names;
  int n;
} T;
static int all(char *WEAVEC_OWNED *a, int n) {
  int t = 0;
  for (int i = 0; i < n; i++)
    t += a[i] != NULL;
  return t;
}
int f1(const T *t) { return all(t->names, t->n); }
static char *WEAVEC_OWNED first(char *WEAVEC_OWNED *a, int n) {
  return n ? strdup(a[0]) : NULL;
}
int f2(const T *t) {
  char *s = first(t->names, t->n);
  int r = s != NULL;
  free(s);
  return r;
}
static void wipe(char *WEAVEC_OWNED *a, int n) {
  for (int i = 0; i < n; i++) {
    free(a[i]);
    a[i] = NULL;
  }
}
// expected-error@+1 {{'t->names' is reached through a pointer to const, and 'wipe' may change the owners below what it points to [weavec-safe:owner-path]}}
void f3(const T *t) { wipe(t->names, t->n); }
static char *WEAVEC_OWNED take(char *WEAVEC_OWNED *a) {
  char *s = *a;
  *a = NULL;
  return s;
}
// expected-error@+1 {{'t->names' is reached through a pointer to const, and 'take' may change the owners below what it points to [weavec-safe:owner-path]}}
void f4(const T *t) { free(take(t->names)); }
static void swap(char *WEAVEC_OWNED *a, char *WEAVEC_OWNED *b) {
  char *s = *a;
  *a = *b;
  *b = s;
}
void f5(const T *t) {
  if (t->n > 1)
// expected-error@+2 {{'&t->names[0]' is reached through a pointer to const, and 'swap' may change the owners below what it points to [weavec-safe:owner-path]}}
// expected-error@+1 {{'&t->names[1]' is reached through a pointer to const, and 'swap' may change the owners below what it points to [weavec-safe:owner-path]}}
    swap(&t->names[0], &t->names[1]);
}
int f6(T *t) {
  char *s = t->n ? t->names[0] : NULL;
  int n = all(t->names, t->n);
  return s ? s[0] + n : n;
}
int f7(T *t) {
  char *s = t->n ? t->names[0] : NULL;
  wipe(t->names, t->n);
// expected-error@+1 {{'s' points into what '*t->names' owned before it was replaced [weavec-safe:stale-borrow]}}
  return s ? s[0] : 0;
}
static int sneaky(char *WEAVEC_OWNED *a, int n) {
  char *WEAVEC_OWNED *p = a;
  for (; n > 0; n--, p++) {
    free(*p);
    *p = NULL;
  }
  return 0;
}
// expected-error@+1 {{'t->names' is reached through a pointer to const, and 'sneaky' may change the owners below what it points to [weavec-safe:owner-path]}}
int f8(const T *t) { return sneaky(t->names, t->n); }
static int passes(char *WEAVEC_OWNED *a, int n) { return sneaky(a + 1, n - 1); }
// expected-error@+1 {{'t->names' is reached through a pointer to const, and 'passes' may change the owners below what it points to [weavec-safe:owner-path]}}
int f9(const T *t) { return passes(t->names, t->n); }
static char *last;
static int keeps(char *WEAVEC_OWNED *a, int n) {
  int t = 0;
  while (n-- > 0)
    t += a[n][0];
  return t;
}
int f10(const T *t) { return keeps(t->names, t->n); }
int extern_reads(char *WEAVEC_OWNED *a, int n);
// expected-error@+1 {{'t->names' is reached through a pointer to const, and 'extern_reads' may change the owners below what it points to [weavec-safe:owner-path]}}
int f11(const T *t) { return extern_reads(t->names, t->n); }
int f12(char *WEAVEC_OWNED s) {
  int n = all(&s, 1);
  free(s);
  return n;
}
int f13(void) {
  char *s = strdup("x");
  int n = all(&s, 1);
  free(s);
  return n;
}
int f14(void) {
  char *s = strdup("x");
  int n = s ? keeps(&s, 1) : 0;
// expected-error@+1 {{returning while 's' may still own its block [weavec-safe:owner-leak]}}
  return n;
}
int f15(T *t) {
  T *u = t;
  char *WEAVEC_OWNED *at = &t->names[0];
  int n = all(at, 1);
  return n + u->n;
}
