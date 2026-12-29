// RFC 0069 amendment 5: a struct taken by value that the function stores
// something else in holds more than its caller lent.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stddef.h>
#include <weavec.h>
struct slice {
  const char *WEAVEC_BORROWED WEAVEC_COUNTED_BY(length) data;
  size_t length;
};
struct slice byAssignment(struct slice in) {
  char text[4] = "abc";
  in = (struct slice){text, 3};
// expected-error@+1 {{'in' was given a borrow that ends with this call, and cannot be returned [weavec-safe:escape]}}
  return in;
}
static void fill(struct slice *s, const char *WEAVEC_COUNTED_BY(n) t, size_t n) { s->data = t; s->length = n; }
struct slice byCall(struct slice in) {
  char text[4] = "abc";
  fill(&in, text, 3);
// expected-error@+1 {{'in' was given a borrow that ends with this call, and cannot be returned [weavec-safe:escape]}}
  return in;
}
struct slice byMember(struct slice in) {
  char text[4] = "abc";
  in.data = text;
  in.length = 3;
// expected-error@+1 {{'in' was given a borrow that ends with this call, and cannot be returned [weavec-safe:escape]}}
  return in;
}
const char *aMember(struct slice in) {
  char text[4] = "abc";
  in = (struct slice){text, 3};
// expected-error@+1 {{'in' was given a borrow that ends with this call, and cannot be returned [weavec-safe:escape]}}
  return in.data;
}
struct slice another(struct slice in, struct slice other) {
  in = other;
  return in;
}
void keepsAnother(struct slice in, struct slice other, struct slice *v) {
  in = other;
  *v = in;
}
/* Accepted: the shorter one first, and a part of what the caller lent. */
size_t shorter(struct slice a, struct slice b) {
  if (b.length < a.length) {
    struct slice t = a;
    a = b;
    b = t;
  }
  return a.length;
}
struct slice rest(struct slice in, size_t n) {
  if (in.length < n)
    return in;
  in.length -= n, in.data += n;
  return in;
}
