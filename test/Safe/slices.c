// RFC 0069 amendment 3: a struct with borrowed members is what those hold, also
// where it is copied: what is read from a parameter's struct goes back into it,
// and into another parameter's that keeps it.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>
#include <weavec.h>
struct bytes { const unsigned char *WEAVEC_BORROWED WEAVEC_COUNTED_BY(len) p; size_t len; };
// A slice that is copied out of a parameter's struct goes back into it.
void same(struct bytes *r) { struct bytes b = *r; *r = b; }
void advance(struct bytes *r) {
  struct bytes b = *r;
  b.p += 1;
  b.len -= 1;
  *r = b;
}
static struct bytes skip(struct bytes b, size_t n) { b.p += n; b.len -= n; return b; }
void skip_two(struct bytes *r) { *r = skip(*r, 2); }
void first(struct bytes *r) { *r = (struct bytes){r->p, 1}; }
void of_another(struct bytes *r, struct bytes *q) {
// expected-error@+1 {{'q' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
  *r = *q;
}
void through_a_local(struct bytes *r, struct bytes *q) {
  struct bytes b = *q;
// expected-error@+1 {{'q' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
  *r = b;
}
void sometimes(struct bytes *r, const unsigned char *WEAVEC_COUNTED_BY(n) p, size_t n, bool c) {
  struct bytes b = *r;
  if (c) { b.p = p; b.len = n; }
// expected-error@+1 {{'r' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
  *r = b;
}
void fill(struct bytes *b);
void filled(struct bytes *r) {
  struct bytes b = *r;
  fill(&b);
  *r = b; // (It may only give one that is always there.)
}
void itself(struct bytes *r) {
  struct bytes b = *r;
  b.p = (const unsigned char *)r;
// expected-error@+1 {{'r' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
  *r = b;
}
// The next part of a caller's bytes, in a struct of the caller's.
bool next(struct bytes *WEAVEC_KEPT_BY(out) r, struct bytes *out) {
  if (r->len < 1)
    return false;
  out->p = r->p;
  out->len = 1;
  r->p += 1;
  r->len -= 1;
  return true;
}
bool unsaid(struct bytes *r, struct bytes *out) {
  if (r->len < 1)
    return false;
// expected-error@+1 {{'r' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
  *out = *r;
  return true;
}
struct outer { struct bytes *inner; };
bool deeper(struct outer *WEAVEC_KEPT_BY(out) o, struct bytes *out) {
// expected-error@+1 {{'p' was loaded from a WEAVEC_BORROWED field, so it is borrowed, and cannot be stored where it outlives the call [weavec-safe:escape]}}
  out->p = o->inner->p;
  out->len = 0;
  return true;
}
int sum(const unsigned char *WEAVEC_COUNTED_BY(n) p, size_t n) {
  struct bytes b = {p, n}, x;
  int s = 0;
  while (next(&b, &x))
    s += x.p[0];
  return s;
}
int after_the_block(size_t n) {
  unsigned char *made = calloc(n, 1);
  if (made == NULL) abort();
  struct bytes b = {made, n}, x = {NULL, 0};
  bool got = next(&b, &x);
  free(made);
// expected-error@+1 {{'x.p' points into what 'made' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  return got ? x.p[0] : 0;
}
struct bytes after_the_frame(void) {
  unsigned char here[4] = {0};
  struct bytes b = {here, 4}, x = {NULL, 0};
  if (!next(&b, &x)) abort();
// expected-error@+1 {{'x' holds borrowed pointers (WEAVEC_BORROWED fields), and cannot be returned [weavec-safe:escape]}}
  return x;
}
struct reader { struct bytes left; };
static bool step(struct reader *in, struct bytes *out) { return next(&in->left, out); }
int in_a_struct(size_t n) {
  unsigned char *made = calloc(n, 1);
  if (made == NULL) abort();
  struct reader in = {{made, n}};
  struct bytes x = {NULL, 0};
  bool got = step(&in, &x);
  free(made);
// expected-error@+1 {{'x.p' points into what 'made' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  return got ? x.p[0] : 0;
}
