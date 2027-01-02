// RFC 0042, amendment 48: a count that visibly shrinks is assigned alone.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
struct b {
  char *WEAVEC_BORROWED WEAVEC_COUNTED_BY(n) p;
  unsigned n;
};
struct file {
  struct b in;
};
static void cut(struct file *f, unsigned n) {
  struct b *b = &f->in;
  if (n <= b->n)
    b->n = n;
}
static void self(struct file *f, unsigned n) {
  struct b *b = &f->in;
  b->p = b->p;
  b->n = n;
}
static void other(struct b *b, unsigned n) {
  if (!(b->n > n && b->p != NULL))
    return;
  if (n % 2)
    abort();
  b->n = n;
}
static void least(struct b *b, unsigned n) { b->n = b->n < n ? b->n : n; }
static void half(struct b *b) { b->n >>= 1; }
// expected-error@+1 {{'n' bounds 'p' and is assigned without it [weavec-safe:counted-pair]}}
static void grows(struct b *b, unsigned n) { b->n = n; }
static void untested(struct b *b, struct b *o, unsigned n) {
  if (n < o->n)
// expected-error@+1 {{'n' bounds 'p' and is assigned without it [weavec-safe:counted-pair]}}
    b->n = n;
}
static void inverted(struct b *b, unsigned n) {
  if (n < b->n)
    return;
// expected-error@+1 {{'n' bounds 'p' and is assigned without it [weavec-safe:counted-pair]}}
  b->n = n;
}
// expected-error@+1 {{'n' bounds 'p' and is assigned without it [weavec-safe:counted-pair]}}
static void most(struct b *b, unsigned n) { b->n = b->n > n ? b->n : n; }
static void either(struct b *b, unsigned n) {
  if (n < b->n || n == 7)
// expected-error@+1 {{'n' bounds 'p' and is assigned without it [weavec-safe:counted-pair]}}
    b->n = n;
}
void all(struct file *f, struct b *o);
void all(struct file *f, struct b *o) {
  cut(f, 1);
  self(f, 2);
  other(o, 3);
  least(o, 4);
  half(o);
  grows(o, 5);
  untested(&f->in, o, 6);
  inverted(o, 7);
  most(o, 8);
  either(o, 9);
}
