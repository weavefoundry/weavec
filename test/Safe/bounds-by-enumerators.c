// RFC 0041 amendment 38: a bound may name an enumerator that is declared at
// file scope, as it may name a macro. A member of the same name comes first; one
// that is negative is no count, and none is an end.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
enum { BLOCK = 16, NEGATIVE = -1 };
enum size { ROWS = 4 };
struct buffer {
  unsigned char *WEAVEC_OWNED WEAVEC_COUNTED_BY(BLOCK) at;
};
struct shadowed {
  int LATER;
  int *WEAVEC_OWNED WEAVEC_COUNTED_BY(LATER) at;
};
enum { LATER = 99 };
struct negative {
// expected-error@+1 {{'NEGATIVE' in the bound of field 'at' names no field of the struct [weavec-safe:bad-annotation]}}
  int *WEAVEC_OWNED WEAVEC_COUNTED_BY(NEGATIVE) at;
};
struct ended {
// expected-error@+1 {{'BLOCK' in the bound of field 'at' names no field of the struct [weavec-safe:bad-annotation]}}
  int *WEAVEC_BORROWED WEAVEC_ENDED_BY(BLOCK) at;
};
struct unknown {
// expected-error@+1 {{'NOWHERE' in the bound of field 'at' names no field of the struct [weavec-safe:bad-annotation]}}
  int *WEAVEC_OWNED WEAVEC_COUNTED_BY(NOWHERE) at;
};
int last(const struct buffer *b) { return b->at[BLOCK - 1]; }
int over(const struct buffer *b) { return b->at[BLOCK]; } // expected-error {{'b->at[BLOCK]' is always out of bounds: 'at' has BLOCK elements [weavec-safe:index-bound]}}
int row(const int *WEAVEC_COUNTED_BY(ROWS) rows) { return rows[ROWS]; } // expected-error {{'rows[ROWS]' is always out of bounds: 'rows' has ROWS elements [weavec-safe:index-bound]}}
int member(const struct shadowed *s) { return s->at[99]; }
