// A pointer and its count, with a test between them that ends the process:
// RFC 0042, amendment 53.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <assert.h>
#include <stdlib.h>
#include <weavec.h>
struct one {
  int *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) a;
  size_t n;
};
struct two {
  int *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) a;
  int *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) b;
  size_t n;
};
void i1(struct one *o, size_t n) {
  o->a = calloc(n, sizeof *o->a);
  if (!o->a)
    abort();
  o->n = n;
}
void i2(struct two *o, size_t n) {
  o->a = calloc(n, sizeof *o->a);
  if (!o->a)
    abort();
  o->b = calloc(n, sizeof *o->b);
  if (!o->b)
    abort();
  o->n = n;
}
void i3(struct two *o, size_t n) {
  o->a = calloc(n, sizeof *o->a);
  o->b = calloc(n, sizeof *o->b);
  if (!o->a || !o->b)
    abort();
  o->n = n;
}
int i5(struct two *o, size_t n) {
  o->a = calloc(n, sizeof *o->a);
  o->b = calloc(n, sizeof *o->b);
  if (!o->a || !o->b)
    return -1;
// expected-error@+1 {{'n' bounds 'a' and is assigned without it [weavec-safe:counted-pair]}}
  o->n = n;
  return 0;
}
int i7(struct one *o, size_t n) {
  o->a = calloc(n, sizeof *o->a);
  if (!o->a)
    exit(1);
// expected-error@+1 {{'n' bounds 'a' and is assigned without it [weavec-safe:counted-pair]}}
  o->n = n;
  return 0;
}
void i8(struct one *o, size_t n) {
  o->a = calloc(n, sizeof *o->a);
  assert(o->a);
  o->n = n;
}
void i9(struct two *o, size_t n) {
  o->a = calloc(n, sizeof *o->a);
  assert(o->a != NULL);
  o->b = calloc(n, sizeof *o->b);
  assert(o->b != NULL);
  o->n = n;
}
// The count that it reads is the one that was there.
void i10(struct one *o, size_t n) {
  o->a = calloc(n, sizeof *o->a);
  if (!o->a || o->n > n)
    abort();
// expected-error@+1 {{'n' bounds 'a' and is assigned without it [weavec-safe:counted-pair]}}
  o->n = n;
}
// A count that has its pointer is not read with the next one.
void i11(struct one *o, size_t n) {
  o->a = calloc(n, sizeof *o->a);
  o->n = n;
  int *b = calloc(2, sizeof *b);
  if (!b)
    abort();
  free(o->a);
  o->a = b;
  o->n = 2;
}
