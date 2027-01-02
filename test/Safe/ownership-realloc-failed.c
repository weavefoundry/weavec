// RFC 0043 amendment 199: a realloc() that returned null took nothing: what
// points into the block does still.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <weavec.h>
struct stream { unsigned char *WEAVEC_BORROWED out; int n; };
void use(struct stream *s);
int ok1(size_t n) {
  char *t = malloc(n);
  if (!t) return -1;
  t[0] = 0;
  char *p = t + 1;
  char *b = realloc(t, 2 * n);
  if (b == NULL) { *p = 2; free(t); return -1; }
  free(b);
  return 0;
}
int bad1(size_t n) {
  char *t = malloc(n);
  if (!t) return -1;
  char *p = t + 1;
  char *b = realloc(t, 2 * n);
// expected-error@+1 {{'p' points into what 't' owned before it was released by 'realloc' [weavec-safe:stale-borrow]}}
  if (b != NULL) { *p = 2; free(b); return -1; }
  free(t);
  return 0;
}
int bad2(size_t n) {
  char *t = malloc(n);
  if (!t) return -1;
  char *p = t + 1;
  char *b = realloc(t, 2 * n);
// expected-error@+1 {{'p' points into what 't' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  if (b == NULL) { free(t); *p = 2; return -1; }
  free(b);
  return 0;
}
int bad3(size_t n, int x) {
  char *t = malloc(n), *u = malloc(n);
  if (!t || !u) { free(t); free(u); return -1; }
  char *p = x ? t + 1 : u + 1;
  if (!x) { free(u); u = NULL; }
  char *b = realloc(t, 2 * n);
// expected-error@+1 {{'p' points into what 'u' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  if (b == NULL) { *p = 2; free(t); free(u); return -1; }
  free(b); free(u);
  return 0;
}
int bad4(size_t n) {
  char *t = malloc(n);
  if (!t) return -1;
  char *p = t + 1;
  char *b = realloc(t, 2 * n);
// expected-error@+1 {{'p' points into what 't' owned before it was released by 'realloc' [weavec-safe:stale-borrow]}}
  *p = 1;
  if (b == NULL) { free(t); return -1; }
  free(b);
  return 0;
}
