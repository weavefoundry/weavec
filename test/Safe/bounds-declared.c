// RFC 0056 §9: `-fweavec-safe-bounds=declared` is the language before found
// bounds: a pointer with no declared bound points to one object, and what
// the default compares with a bound found at run time is an error
// (`index-single`, `call-args`), each with the fix its evidence proposes.
// The same file compiles under the default.
// RUN: %weavec_cc -fsyntax-only -fweavec-safe-bounds=declared -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// RUN: %weavec_cc -fsyntax-only -Werror %s
// RUN: not %weavec_cc -fsyntax-only -fweavec-safe-bounds=declared -fno-caret-diagnostics %s 2>&1 | FileCheck %s --check-prefix=NOTE
#include <stddef.h>
#include <string.h>
#include <weavec.h>

struct buffer { char *data; size_t length; };

WEAVEC_SAFE int third(const int *p) {
  return p[2];                    // expected-error {{'p' points to one object and cannot be indexed or offset [weavec-safe:index-single]}}
}
// NOTE: bounds-declared.c:[[@LINE-2]]:10: error: 'p' points to one object and cannot be indexed or offset [weavec-safe:index-single]
// NOTE-NEXT: note: fix (likely): declare it 'const int *WEAVEC_COUNTED_BY(3) p'

WEAVEC_SAFE void put(struct buffer *b, size_t i, char c) {
  b->data[i] = c;                 // expected-error {{'b->data' points to one object and cannot be indexed or offset [weavec-safe:index-single]}}
}

WEAVEC_SAFE const char *skip(const char *p WEAVEC_LIFETIMEBOUND) {
  while (*p == ' ')
    p++;                          // expected-error {{[weavec-safe:index-single]}}
  return p;
}

WEAVEC_SAFE void copy(char *to, const char *from, size_t n) {
  memcpy(to, from, n);            // expected-error {{'to' points to one object, and 'memcpy' may access more than its 1 byte through it [weavec-safe:call-args]}} expected-error {{'from' points to one object, and 'memcpy' may access more than its 1 byte through it [weavec-safe:call-args]}}
}
WEAVEC_SAFE void clear(void *p, size_t n) {
  memset(p, 0, n);                // expected-error {{'memset' accesses bytes through 'p', and nothing says how many it has [weavec-safe:call-args]}}
}

WEAVEC_SAFE int sum(const int *WEAVEC_COUNTED_BY(n) values, size_t n);
WEAVEC_SAFE int some(const int *p, size_t n) {
  return sum(p, n);               // expected-error {{the argument for 'values' of 'sum' must have bounds, and this pointer points to one object [weavec-safe:call-args]}}
}

// A declared bound is the same in both modes.
WEAVEC_SAFE int counted(const int *WEAVEC_COUNTED_BY(n) v, size_t n) {
  int total = 0;
  for (size_t i = 0; i < n; ++i)
    total += v[i];
  return total;
}
