// RFC 0043: two arrays of a struct whose elements are released in two loops
// before both arrays are (amendment 315).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
struct t {
  char *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) a;
  char *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(m) b;
  size_t n, m;
};
void a(struct t *WEAVEC_OWNED t) {
  for (size_t i = 0; i < t->n; i++)
    free(t->a[i]);
  for (size_t i = 0; i < t->m; i++)
    free(t->b[i]);
  free(t->a);
  free(t->b);
  free(t);
}
void b(struct t *WEAVEC_OWNED t) {
  size_t i = 0, j = 0;
  while (i < t->n) {
    free(t->a[i]);
    i++;
  }
  while (j < t->m) {
    free(t->b[j]);
    j++;
  }
  free(t->a);
  free(t->b);
  free(t);
}
void c(struct t *WEAVEC_OWNED t) {
  size_t i = 0;
  while (i < t->n) {
    free(t->a[i]);
    i++;
  }
  size_t j = 0;
  while (j < t->m) {
    free(t->b[j]);
    j++;
  }
  free(t->a);
  free(t->b);
  free(t);
}

void d(struct t *WEAVEC_OWNED t) {
  for (size_t i = 0; i < t->n; i++)
// expected-error@+1 {{'t->a[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    free(t->a[i]);
  for (size_t i = 0; i < t->m; i++) {
    free(t->b[i]);
    puts(t->a[i]);
  }
  free(t->a);
  free(t->b);
  free(t);
}
void e(struct t *WEAVEC_OWNED t) {
  for (size_t i = 0; i < t->n; i++)
// expected-error@+1 {{'t->a[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    free(t->a[i]);
  char *s = t->a[0];
  free(t->a);
// expected-error@+1 {{the elements of 't->b' may still own blocks when 't->b' is released: 't->b[i]' [weavec-safe:owner-leak]}}
  free(t->b);
  free(t);
}
