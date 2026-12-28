// RFC 0042 amendment 43: sizes held in locals, and those of structs with flexible
// arrays.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stddef.h>
#include <string.h>
#include <weavec.h>

struct item {
  int v;
};
struct pair {
  struct item *item;
  int n;
};
struct table {
  int n;
  struct item *items[];
};

void held(struct pair *WEAVEC_COUNTED_BY(n) v, size_t n) {
  size_t size = n * sizeof(struct pair);
  memset(v, 0, size);
}
void changed(struct pair *WEAVEC_COUNTED_BY(n) v, size_t n) {
  size_t size = n * sizeof(struct pair);
  size -= 3;
// expected-error@+1 {{writing 'struct pair' as bytes could forge the pointers it holds [weavec-safe:pointer-bytes]}}
  memset(v, 0, size); // bad
}
void in_part(struct pair *WEAVEC_COUNTED_BY(n) v, size_t n) {
  size_t size = n * 5;
// expected-error@+1 {{writing 'struct pair' as bytes could forge the pointers it holds [weavec-safe:pointer-bytes]}}
  memset(v, 0, size); // bad
}
void narrowed(struct pair *WEAVEC_COUNTED_BY(n) v, size_t n) {
  unsigned char size = (unsigned char)(n * sizeof(struct pair));
// expected-error@+1 {{writing 'struct pair' as bytes could forge the pointers it holds [weavec-safe:pointer-bytes]}}
  memset(v, 0, size); // bad
}
void other_bytes(struct pair *WEAVEC_COUNTED_BY(n) v, size_t n) {
  size_t size = n * sizeof(struct pair);
// expected-error@+1 {{writing 'struct pair' as bytes could forge the pointers it holds [weavec-safe:pointer-bytes]}}
  memset(v, 1, size); // bad
}
void flexible(struct table *t, size_t n) {
  memset(t, 0, sizeof *t + n * sizeof(struct item *));
}
void flexible_part(struct table *t, size_t n) {
// expected-error@+1 {{writing 'struct table' as bytes could forge the pointers it holds [weavec-safe:pointer-bytes]}}
  memset(t, 0, sizeof *t + n * 3); // bad
}
void no_array(struct pair *p, size_t n) {
// expected-error@+1 {{writing 'struct pair' as bytes could forge the pointers it holds [weavec-safe:pointer-bytes]}}
  memset(p, 0, sizeof *p + n * sizeof(struct item *)); // bad
}
