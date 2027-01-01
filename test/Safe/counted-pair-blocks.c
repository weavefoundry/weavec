// A struct that starts as zero, whose count is set within an 'if' or an
// 'else' that says that its block was allocated (RFC 0042 amendment 50).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
struct vec {
  int *WEAVEC_COUNTED_BY(n) WEAVEC_OWNED p;
  size_t n;
};
int a(struct vec *v, size_t n) {
  *v = (struct vec){0};
  v->p = calloc(n, sizeof *v->p);
  if (!v->p)
    return 0;
  else {
    v->n = n;
    return 1;
  }
}
int b(struct vec *v, size_t n) {
  *v = (struct vec){0};
  v->p = calloc(n, sizeof *v->p);
  if (v->p)
    v->n = n;
  return v->p != NULL;
}
int c(struct vec *v, size_t n) {
  *v = (struct vec){0};
  if ((v->p = calloc(n, sizeof *v->p)) != NULL) {
    v->n = n;
    return 1;
  }
  return 0;
}
struct vec *WEAVEC_OWNED d(size_t n) {
  struct vec *v = calloc(1, sizeof *v);
  if (v) {
    v->p = calloc(n, sizeof *v->p);
    if (v->p) {
      v->n = n;
      return v;
    }
    free(v);
  }
  return NULL;
}
int e(struct vec *v, size_t n) {
  free(v->p);
  v->p = calloc(n, sizeof *v->p);
  if (v->p)
// expected-error@+1 {{'n' bounds 'p' and is assigned without it [weavec-safe:counted-pair]}}
    v->n = n;
  return v->p != NULL;
}
int f(struct vec *v, size_t n) {
  *v = (struct vec){0};
  v->p = calloc(n, sizeof *v->p);
  if (v->p) {
// expected-error@+1 {{'p' is used before its count 'n' is set [weavec-safe:counted-pair]}}
    v->p[0] = 1;
    v->n = n;
  }
  return v->p != NULL;
}
