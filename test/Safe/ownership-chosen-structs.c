// A struct with owners is moved through '?:' as through an 'if', and flags
// that one statement sets are both known (RFC 0043, amendments 362 and 363).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
struct list {
  int *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) ids;
  int n;
};
struct query {
  struct list found;
  int depth;
};
static struct list make(int n) {
  struct list l = {calloc((size_t)n, sizeof(int)), n};
  if (!l.ids)
    l.n = 0;
  return l;
}
static struct list both(struct list a, struct list b) {
  free(b.ids);
  return a;
}
static struct list either(struct list a, struct list b) {
  free(a.ids);
  return b;
}
struct list chosen(struct list a, struct list b, int c) {
  struct list r = c ? a : b;
  free(c ? b.ids : a.ids);
  return r;
}
struct list returned(struct list a, int c) {
  if (!c)
    free(a.ids);
  return c ? a : (struct list){0};
}
void stored(struct query *q, struct list a, struct list b, int c) {
  free(q->found.ids);
  q->found = c ? a : b;
  free(c ? b.ids : a.ids);
}
/* The first is taken as it is, and the others are joined to it. */
struct list all(const int *or, int n) {
  struct list r = {0};
  int first = 1, other = 0;
  for (int i = 0; i < n; i++) {
    if (or[i]) {
      other = 1;
      continue;
    }
    struct list next = make(i);
    r = first ? next : other ? either(r, next) : both(r, next);
    first = other = 0;
  }
  return r;
}
struct list one_is_lost(struct list a, struct list b, int c) {
  struct list r = c ? a : b;
// expected-error@+2 {{returning while 'a.ids' may still own its block, when 'c' is 0 [weavec-safe:owner-leak]}}
// expected-error@+1 {{returning while 'b.ids' may still own its block, when 'c' is not 0 [weavec-safe:owner-leak]}}
  return r;
}
struct list one_goes_on(struct list a, struct list b, int c) {
  struct list r = c ? a : b;
// expected-error@+1 {{'a.ids' is used after it may have been moved into 'r' [weavec-safe:owner-moved]}}
  free(a.ids);
// expected-error@+1 {{'b.ids' is used after it may have been moved into 'r' [weavec-safe:owner-moved]}}
  free(b.ids);
  return r;
}
struct list stays_first(int n) {
  struct list r = {0};
  int first = 1, other = 0;
  for (int i = 0; i < n; i++) {
    struct list next = make(i);
// expected-error@+1 {{'r.ids' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
    r = first ? next : both(r, next);
    first = other = 1;
  }
  return other ? r : r;
}
