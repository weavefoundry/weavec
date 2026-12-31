// RFC 0043, amendment 297: what a function that calls itself leaves in what it is
// given, by its result.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
typedef struct V V;
struct V {
  char *WEAVEC_OWNED s;
  V *WEAVEC_OWNED kid;
};
typedef struct {
  int at, end;
} R;
void clear(V *WEAVEC_DROPS v);
static bool str(R *r, V *out) {
  char *d = strdup("a");
  if (!d)
    return false;
  r->at++;
  out->s = d;
  return true;
}
// Nothing where it fails.
static bool good(R *r, V *out) {
  if (r->at < 5)
    return str(r, out);
  if (r->at < 7)
    return good(r, out);
  return false;
}
void a1(R *r) {
  V v = {0};
  if (good(r, &v))
    clear(&v);
}
void a2(R *r) {
  V v = {0};
  if (!good(r, &v))
    return;
  clear(&v);
}
void a3(R *r) {
  V v = {0};
  good(r, &v);
// expected-error@+1 {{'v' goes out of scope while it may still own blocks [weavec-safe:owner-leak]}}
}
// A block where it fails.
static bool bad(R *r, V *out) {
  if (r->at < 5) {
    str(r, out);
    return false;
  }
  if (r->at < 7)
    return bad(r, out);
  return false;
}
void b1(R *r) {
  V v = {0};
  if (bad(r, &v))
    clear(&v);
// expected-error@+1 {{'v' goes out of scope while it may still own blocks, when 'bad(r, &v)' is false [weavec-safe:owner-leak]}}
}
// Where the inner one fails too.
static bool both(R *r, V *out) {
  if (r->at < 5)
    return str(r, out);
  if (r->at < 7)
    return !both(r, out);
  return false;
}
void b2(R *r) {
  V v = {0};
  if (both(r, &v))
    clear(&v);
// expected-error@+1 {{'v' goes out of scope while it may still own blocks, when 'both(r, &v)' is false [weavec-safe:owner-leak]}}
}
// Each of two.
static bool two(R *r, V *out);
static bool one(R *r, V *out) {
  if (r->at < 5)
    return str(r, out);
  return two(r, out);
}
static bool two(R *r, V *out) {
  if (r->at < 7)
    return false;
  return one(r, out);
}
void c1(R *r) {
  V v = {0};
  if (one(r, &v))
    clear(&v);
}
void c2(R *r) {
  V v = {0};
  if (two(r, &v))
    clear(&v);
}
static bool two3(R *r, V *out);
static bool one3(R *r, V *out) {
  if (r->at < 5)
    return str(r, out);
  return two3(r, out);
}
static bool two3(R *r, V *out) {
  if (r->at < 7) {
    str(r, out);
    return false;
  }
  return one3(r, out);
}
void d1(R *r) {
  V v = {0};
  if (one3(r, &v))
    clear(&v);
// expected-error@+1 {{'v' goes out of scope while it may still own blocks, when 'one3(r, &v)' is false [weavec-safe:owner-leak]}}
}
void d2(R *r) {
  V v = {0};
  if (two3(r, &v))
    clear(&v);
// expected-error@+1 {{'v' goes out of scope while it may still own blocks, when 'two3(r, &v)' is false [weavec-safe:owner-leak]}}
}
// It empties what it was given.
static void empty(R *r, V *v) {
  if (r->at < 5) {
    free(v->s);
    v->s = NULL;
    return;
  }
  empty(r, v);
}
void e1(R *r) {
  V v = {0};
  if (!str(r, &v))
    return;
  empty(r, &v);
}
static void perhaps(R *r, V *v) {
  if (r->at < 5) {
    free(v->s);
    v->s = NULL;
    return;
  }
  if (r->at < 7)
    return;
  perhaps(r, v);
}
void e2(R *r) {
  V v = {0};
  if (!str(r, &v))
    return;
  perhaps(r, &v);
// expected-error@+1 {{'v' goes out of scope while it may still own blocks [weavec-safe:owner-leak]}}
}
// It returns what it made.
static V *WEAVEC_OWNED make(int n) {
  V *v = calloc(1, sizeof *v);
  if (!v)
    return NULL;
  if (n > 0)
    v->kid = make(n - 1);
  return v;
}
void f1(void) {
  V *v = make(3);
  if (v) {
    V *k = v->kid;
    v->kid = NULL;
    free(v);
// expected-error@+2 {{'k->s' may still own its block when 'k' is released [weavec-safe:owner-leak]}}
// expected-error@+1 {{'k->kid' may still own its block when 'k' is released [weavec-safe:owner-leak]}}
    free(k);
  }
}
// Only through itself: it never returns.
static V *WEAVEC_OWNED loop(int n) { return loop(n - 1); }
void f2(void) {
  V *v = loop(3);
  if (v) {
    clear(v);
    free(v);
  }
}
