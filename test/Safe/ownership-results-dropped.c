// RFC 0043, amendment 290: a function that takes a block with some results,
// and a caller that does not look at which it was.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
typedef struct V {
  char *WEAVEC_OWNED at[4];
  int n;
} V;
typedef struct R {
  char *WEAVEC_OWNED name;
} R;
static bool put(V *v, char *WEAVEC_OWNED k) {
  if (v->n >= 4)
    return false;
  free(v->at[v->n]);
  v->at[v->n++] = k;
  return true;
}
static bool putr(V *v, R k) {
  if (v->n >= 4)
    return false;
  free(v->at[v->n]);
  v->at[v->n++] = k.name;
  return true;
}
static bool b1(V *v, char *WEAVEC_OWNED k) {
  put(v, k);
// expected-error@+1 {{returning while 'k' may still own its block [weavec-safe:owner-leak]}}
  return true;
}
static bool b2(V *v, char *WEAVEC_OWNED k) {
  if (v->n == 9)
// expected-error@+1 {{returning while 'k' may still own its block [weavec-safe:owner-leak]}}
    return false;
  put(v, k);
// expected-error@+1 {{returning while 'k' may still own its block [weavec-safe:owner-leak]}}
  return true;
}
static bool b3(V *v, R k) {
  if (v->n == 9)
// expected-error@+1 {{returning while 'k.name' may still own its block [weavec-safe:owner-leak]}}
    return false;
  putr(v, k);
// expected-error@+1 {{returning while 'k.name' may still own its block [weavec-safe:owner-leak]}}
  return true;
}
static bool b4(V *v, char *WEAVEC_OWNED k) {
  if (v->n == 9)
    return false;
  bool ok = put(v, k);
  v->n--;
  return ok;
}
static bool b5(V *v, R k) {
  if (v->n == 9)
    return false;
  bool ok = putr(v, k);
  v->n--;
  return ok;
}
#define T(i, f)                                                                \
  static void t##i(V *n) {                                                     \
    char *WEAVEC_OWNED k = strdup("a");                                        \
    if (!k)                                                                    \
      return;                                                                  \
    if (!f(n, k))                                                              \
      free(k);                                                                 \
  }
#define U(i, f)                                                                \
  static void t##i(V *n) {                                                     \
    R k = {strdup("a")};                                                       \
    if (!k.name)                                                               \
      return;                                                                  \
    if (!f(n, k))                                                              \
      free(k.name);                                                            \
  }
T(0, put)
U(9, putr)
// expected-error@+1 {{'k' is used after it was moved to 'b1' [weavec-safe:owner-moved]}}
T(1, b1)
// expected-error@+1 {{'k' is used after it was moved to 'b2' [weavec-safe:owner-moved]}}
T(2, b2)
// expected-error@+1 {{'k.name' is used after it was moved to 'b3' [weavec-safe:owner-moved]}}
U(3, b3)
T(4, b4)
U(5, b5)
int main(void) {
  V n = {0};
  t0(&n);
  t9(&n);
  t1(&n);
  t2(&n);
  t3(&n);
  t4(&n);
  t5(&n);
  for (int i = 0; i < 4; i++)
// expected-error@+1 {{'n.at[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    free(n.at[i]);
  return 0;
}
