// RFC 0043, amendment 292: a function that calls itself with a block it was
// given: with which results it takes the block.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
typedef struct N {
  struct N *WEAVEC_OWNED l, *WEAVEC_OWNED r;
  char *WEAVEC_OWNED key;
  int id;
} N;
static N *WEAVEC_OWNED make(char *WEAVEC_OWNED key) {
  N *n = calloc(1, sizeof *n);
  if (!n)
    abort();
  n->key = key;
  return n;
}
static bool g1(N *n, char *WEAVEC_OWNED k) {
  int c = strcmp(k, n->key);
  if (c == 0)
    return false;
  if (c < 0) {
    if (n->l)
      return g1(n->l, k);
    n->l = make(k);
    return true;
  }
  if (n->r)
    return g1(n->r, k);
  n->r = make(k);
  return true;
}
static int g2(N *n, char *WEAVEC_OWNED k) {
  int c = strcmp(k, n->key);
  if (c == 0)
    return -1;
  N *WEAVEC_OWNED *at = c < 0 ? &n->l : &n->r;
  if (*at)
    return g2(*at, k);
  *at = make(k);
  return 0;
}
static bool b1(N *n, char *WEAVEC_OWNED k) {
  int c = strcmp(k, n->key);
  if (c == 0)
// expected-error@+1 {{returning while 'k' may still own its block [weavec-safe:owner-leak]}}
    return false;
  if (c < 0) {
    if (n->l)
      return !b1(n->l, k);
    n->l = make(k);
    return true;
  }
  if (n->r)
    return b1(n->r, k);
  n->r = make(k);
  return true;
}
static bool b2(N *n, char *WEAVEC_OWNED k) {
  int c = strcmp(k, n->key);
  if (c == 0)
// expected-error@+1 {{returning while 'k' may still own its block [weavec-safe:owner-leak]}}
    return false;
  if (n->l) {
    b2(n->l, k);
    return true;
  }
  n->l = make(k);
  return true;
}
static bool g3(N *n, char *WEAVEC_OWNED k) {
  int c = strcmp(k, n->key);
  if (c == 0)
    return false;
  if (n->l) {
    if (!g3(n->l, k))
      return false;
    n->id++;
    return true;
  }
  n->l = make(k);
  return true;
}
static bool b3(N *n, char *WEAVEC_OWNED k) {
  int c = strcmp(k, n->key);
  if (c == 0)
// expected-error@+1 {{returning while 'k' may still own its block [weavec-safe:owner-leak]}}
    return false;
  if (n->l) {
    if (!b3(n->l, k)) {
// expected-error@+1 {{'k' is used after it was moved to 'b3' [weavec-safe:owner-moved]}}
      free(k);
      return false;
    }
    n->id++;
    return true;
  }
  n->l = make(k);
  return true;
}
static bool e2(N *n, char *WEAVEC_OWNED k);
static bool e1(N *n, char *WEAVEC_OWNED k) {
  if (n->l)
    return e2(n->l, k);
  if (n->id)
    return false;
  n->l = make(k);
  return true;
}
static bool e2(N *n, char *WEAVEC_OWNED k) {
  if (n->r)
    return e1(n->r, k);
  if (n->id)
    return false;
  n->r = make(k);
  return true;
}
static bool h2(N *n, char *WEAVEC_OWNED k);
static bool h1(N *n, char *WEAVEC_OWNED k) {
  if (n->l)
    return !h2(n->l, k);
  if (n->id)
// expected-error@+1 {{returning while 'k' may still own its block [weavec-safe:owner-leak]}}
    return false;
  n->l = make(k);
  return true;
}
static bool h2(N *n, char *WEAVEC_OWNED k) {
  if (n->r)
    return h1(n->r, k);
  if (n->id)
// expected-error@+1 {{returning while 'k' may still own its block [weavec-safe:owner-leak]}}
    return false;
  n->r = make(k);
  return true;
}
static bool never(N *n, char *WEAVEC_OWNED k) {
  if (n->l)
    return never(n->l, k);
// expected-error@+1 {{returning while 'k' may still own its block [weavec-safe:owner-leak]}}
  return false;
}
#define T(i, f)                                                                \
  static void t##i(N *n) {                                                     \
    char *WEAVEC_OWNED k = strdup("a");                                        \
    if (!k)                                                                    \
      return;                                                                  \
    if (!f(n, k))                                                              \
      free(k);                                                                 \
  }
T(1, g1)
T(3, g3)
// expected-error@+1 {{'k' is used after it was moved to 'b2' [weavec-safe:owner-moved]}}
T(5, b2)
// expected-error@+1 {{'k' is used after it was moved to 'b3' [weavec-safe:owner-moved]}}
T(6, b3)
T(7, e1)
T(8, e2)
// expected-error@+1 {{'k' is given up again after it was moved to 'h1' [weavec-safe:owner-moved]}}
T(9, h1)
// expected-error@+1 {{'k' is given up again after it was moved to 'h2' [weavec-safe:owner-moved]}}
T(10, h2)
// expected-error@+1 {{'k' is used after it was moved to 'never' [weavec-safe:owner-moved]}}
T(11, never)
// expected-error@+1 {{'k' is given up again after it was moved to 'b1' [weavec-safe:owner-moved]}}
T(4, b1)
static void t2(N *n) {
  char *WEAVEC_OWNED k = strdup("a");
  if (!k)
    return;
  if (g2(n, k) < 0)
    free(k);
}
int main(void) {
  N *n = make(NULL);
  t1(n);
  t2(n);
  t3(n);
  t4(n);
  t5(n);
  t6(n);
  t7(n);
  t8(n);
  t9(n);
  t10(n);
  t11(n);
// expected-error@+3 {{'n->l' may still own its block when 'n' is released [weavec-safe:owner-leak]}}
// expected-error@+2 {{'n->r' may still own its block when 'n' is released [weavec-safe:owner-leak]}}
// expected-error@+1 {{'n->key' may still own its block when 'n' is released [weavec-safe:owner-leak]}}
  free(n);
  return 0;
}
