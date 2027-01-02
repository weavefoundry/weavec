// RFC 0043, amendment 290: a function that takes a struct by value with some
// results, and leaves what it owns to its caller with the others.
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
  R *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) at;
  int n, cap;
} V;
typedef struct {
  char *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) at;
  int n, cap;
} P;
static bool push(V *v, R r) {
  if (v->n == v->cap) {
    int cap = v->cap ? v->cap * 2 : 4;
    R *at = realloc(v->at, (size_t)cap * sizeof *at);
    if (!at)
      return false;
    v->at = at;
    v->cap = cap;
  }
  v->at[v->n++] = r;
  return true;
}
static bool ppush(P *v, char *WEAVEC_OWNED r) {
  if (v->n == v->cap) {
    int cap = v->cap ? v->cap * 2 : 4;
    char *WEAVEC_OWNED *at = realloc(v->at, (size_t)cap * sizeof *at);
    if (!at)
      return false;
    memset(at + v->cap, 0, (size_t)(cap - v->cap) * sizeof *at);
    v->at = at;
    v->cap = cap;
  }
  v->at[v->n++] = r;
  return true;
}
static bool pa1(P *v, const char *s) {
  char *r = strdup(s);
  if (!r)
    return false;
  if (!ppush(v, r)) {
    free(r);
    return false;
  }
  return true;
}
static bool a1(V *v, const char *s) {
  R r = {1, strdup(s)};
  if (!r.name)
    return false;
  if (!push(v, r)) {
    free(r.name);
    return false;
  }
  return true;
}
static bool a2(V *v, const char *s) {
  R r = {1, strdup(s)};
  if (push(v, r))
    return true;
  free(r.name);
  return false;
}
static bool a3(V *v, const char *s) {
  R r = {1, strdup(s)};
  bool ok = push(v, r);
  if (!ok)
    free(r.name);
  return ok;
}
static bool b1(V *v, const char *s) {
  R r = {1, strdup(s)};
  push(v, r);
// expected-error@+1 {{returning while 'r.name' may still own its block, which 'push' takes only with some results [weavec-safe:owner-leak]}}
  return true;
}
static bool b2(V *v, const char *s) {
  R r = {1, strdup(s)};
  push(v, r);
// expected-error@+1 {{'r.name' is used after it may have been moved to 'push' [weavec-safe:owner-moved]}}
  free(r.name);
  return true;
}
static bool b3(V *v, const char *s) {
  R r = {1, strdup(s)};
  if (push(v, r)) {
// expected-error@+1 {{'r.name' is used after it was moved to 'push' [weavec-safe:owner-moved]}}
    free(r.name);
    return false;
  }
// expected-error@+1 {{returning while 'r.name' may still own its block [weavec-safe:owner-leak]}}
  return true;
}
static void pmove(P *a, P *b) {
  for (int i = 0; i < b->n; i++)
    if (ppush(a, b->at[i]))
      b->at[i] = NULL;
}
static void move(V *a, V *b) {
  for (int i = 0; i < b->n; i++)
    if (push(a, b->at[i]))
      b->at[i].name = NULL;
}
static void move2(V *a, V *b) {
  for (int i = 0; i < b->n; i++)
    if (push(a, b->at[i]))
      b->at[i] = (R){0};
}
static void movb(V *a, V *b) {
  for (int i = 0; i < b->n; i++)
// expected-error@+1 {{the owners in 'b->at[i]' are moved out and it still holds them [weavec-safe:owner-slot]}}
    if (push(a, b->at[i]))
      b->at[i].id = 0;
}
static void movc(V *a, V *b) {
  for (int i = 0; i < b->n; i++)
// expected-error@+1 {{the owners in 'b->at[i]' are moved out and it still holds them [weavec-safe:owner-slot]}}
    push(a, b->at[i]);
}
int main(void) {
  V v = {0}, w = {0};
  P p = {0}, q = {0};
  a1(&v, "a");
  a2(&v, "b");
  a3(&v, "c");
  b1(&v, "d");
  b2(&v, "e");
  b3(&v, "f");
  move(&w, &v);
  move2(&v, &w);
  movb(&v, &w);
  movc(&v, &w);
  pa1(&p, "x");
  pmove(&q, &p);
  for (int i = 0; i < v.n; i++)
    free(v.at[i].name);
  free(v.at);
  for (int i = 0; i < w.n; i++)
    free(w.at[i].name);
  free(w.at);
  for (int i = 0; i < p.n; i++)
    free(p.at[i]);
  free(p.at);
  for (int i = 0; i < q.n; i++)
    free(q.at[i]);
  free(q.at);
  return 0;
}
