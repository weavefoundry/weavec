// RFC 0063, amendment 9: WEAVEC_OWNED_IF on a struct that is passed by value.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
typedef struct {
  int id;
  char *WEAVEC_OWNED name;
} R;
typedef struct {
  R at[4];
  int n;
} V;
bool e1(V *v, R WEAVEC_OWNED_IF(return) r) {
  if (v->n == 4) {
    free(r.name);
// expected-error@+1 {{returning false after 'r.name' was released by 'free', and 'WEAVEC_OWNED_IF(return)' leaves it to the caller then [weavec-safe:owner-moved]}}
    return false;
  }
  free(v->at[v->n].name);
  v->at[v->n++] = r;
  return true;
}
bool e2(V *v, R WEAVEC_OWNED_IF(return) r) {
  if (v->n == 4)
// expected-error@+1 {{returning true while 'r.name' may still own its block, which 'WEAVEC_OWNED_IF(return)' says that the function took [weavec-safe:owner-leak]}}
    return true;
  free(v->at[v->n].name);
  v->at[v->n++] = r;
  return true;
}
int e3(V *v, R WEAVEC_OWNED_IF(return == 0) r) {
  if (v->n == 4)
    return -1;
  free(v->at[v->n].name);
  v->at[v->n++] = r;
  return 0;
}
int e4(V *v, R WEAVEC_OWNED_IF(return == 0) r);
int e5(V *v, R r);
static bool c1(V *v) {
  R r = {1, strdup("a")};
  if (e4(v, r) != 0) {
    free(r.name);
    return false;
  }
  return true;
}
static bool c2(V *v) {
  R r = {1, strdup("a")};
  if (e4(v, r) == 0) {
// expected-error@+1 {{'r.name' is used after it was moved to 'e4' [weavec-safe:owner-moved]}}
    free(r.name);
    return false;
  }
// expected-error@+1 {{returning while 'r.name' may still own its block [weavec-safe:owner-leak]}}
  return true;
}
static bool c3(V *v) {
  R r = {1, strdup("a")};
  if (e5(v, r) != 0) {
// expected-error@+1 {{'r.name' is used after it was moved to 'e5' [weavec-safe:owner-moved]}}
    free(r.name);
    return false;
  }
  return true;
}
static bool c4(V *v) {
  R r = {1, strdup("a")};
// expected-error@+1 {{returning while 'r.name' may still own its block, which 'e4' takes only with some results [weavec-safe:owner-leak]}}
  return e4(v, r) == 0;
}
static bool c5(V *v) {
  R r = {1, strdup("a")};
  return e5(v, r) == 0;
}
int (*const f1)(V *v, R WEAVEC_OWNED_IF(return == 0) r) = e3;
// expected-error@+1 {{'e3' takes the block of parameter 2 with other results, and the type of the function pointer it is given to says otherwise [weavec-safe:owner-source]}}
int (*const f2)(V *v, R r) = e3;
int main(void) {
  V v = {0};
  c1(&v);
  c2(&v);
  c3(&v);
  c4(&v);
  c5(&v);
  return 0;
}
