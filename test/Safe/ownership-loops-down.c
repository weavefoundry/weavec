// RFC 0043: a loop that counts down and releases the element before its
// index, and the array after it.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
struct v {
  size_t n;
  char *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) d;
};
void g(struct v *WEAVEC_OWNED v) {
  size_t i = v->n;
  while (i > 0) {
    free(v->d[i - 1]);
    i--;
  }
  free(v->d);
  free(v);
}
void g1(struct v *WEAVEC_OWNED v) {
  size_t i = v->n;
  while (i != 0) {
    free(v->d[i - 1]);
    i--;
  }
  free(v->d);
  free(v);
}
void g2(struct v *WEAVEC_OWNED v) {
  size_t i = v->n;
  while (i) {
    free(v->d[i - 1]);
    --i;
  }
  free(v->d);
  free(v);
}
void g3(struct v *WEAVEC_OWNED v) {
  for (size_t i = v->n; i > 0; i--)
    free(v->d[i - 1]);
  free(v->d);
  free(v);
}
void b1(struct v *WEAVEC_OWNED v) {
  size_t i = v->n;
  while (i > 0) {
// expected-error@+1 {{'v->d[i - 1]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    free(v->d[i - 1]);
    i--;
    i = v->n;
  }
  free(v->d);
  free(v);
}
void b2(struct v *WEAVEC_OWNED v) {
  size_t i;
  for (i = v->n; i > 0; i--) {
// expected-error@+1 {{'v->d[i - 1]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    free(v->d[i - 1]);
    free(v->d[i - 1]);
  }
  free(v->d);
  free(v);
}
