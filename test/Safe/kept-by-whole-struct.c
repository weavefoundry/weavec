// RFC 0069 amendment 2: a struct that is made of a parameter's members, stored
// as a whole in the struct that keeps it.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// expected-no-diagnostics
#include <weavec.h>
struct chunk { const unsigned char *WEAVEC_BORROWED data; int len; };
/* Accepted: 'input' is by value and says where it is kept. */
int url(struct chunk WEAVEC_KEPT_BY(out) input, int at, struct chunk *out) {
  struct chunk result = {input.data + at, input.len - at};
  *out = result;
  return at;
}
/* The same stores, member by member, are accepted. */
int url2(struct chunk WEAVEC_KEPT_BY(out) input, int at, struct chunk *out) {
  out->data = input.data + at;
  out->len = input.len - at;
  return at;
}
