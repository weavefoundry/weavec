// RFC 0041 amendment 39: a bound may name a macro that expands to a constant
// expression of integers; RFC 0071 amendment 1: the indexes know it.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <weavec.h>
#define W 160
#define H 144
#define P (W * H)
#define Q (P + 2 * 3 - 1)
#define A B
#define B A
#define C (W << 2) / 4
#define D (4 - 5)
#define Z (sizeof(int) * 2)
#define BIG (50000 * 50000)
struct a { unsigned char b[P]; unsigned char *WEAVEC_COUNTED_BY(P) f; unsigned char *WEAVEC_COUNTED_BY(Q) q; unsigned char *WEAVEC_COUNTED_BY(C) c; };
// expected-error@+1 {{'A' in the bound of field 'f' names no field of the struct [weavec-safe:bad-annotation]}}
struct b1 { char *WEAVEC_COUNTED_BY(A) f; };
// expected-error@+1 {{'D' in the bound of field 'f' names no field of the struct [weavec-safe:bad-annotation]}}
struct b2 { char *WEAVEC_COUNTED_BY(D) f; };
// expected-error@+1 {{'Z' in the bound of field 'f' names no field of the struct [weavec-safe:bad-annotation]}}
struct b3 { char *WEAVEC_COUNTED_BY(Z) f; };
// expected-error@+1 {{'BIG' in the bound of field 'f' names no field of the struct [weavec-safe:bad-annotation]}}
struct b4 { char *WEAVEC_COUNTED_BY(BIG) f; };
int g(struct a *s) { return s->q[23044] + s->c[159]; }
// expected-error@+1 {{'s->q[23045]' is always out of bounds: 'q' has Q elements [weavec-safe:index-bound]}}
int h(struct a *s) { return s->q[23045]; }
// expected-error@+1 {{'s->c[160]' is always out of bounds: 'c' has C elements [weavec-safe:index-bound]}}
int k(struct a *s) { return s->c[160]; }
// expected-error@+1 {{'x[23040]' is always out of bounds: 'x' has P elements [weavec-safe:index-bound]}}
int p(const char *WEAVEC_COUNTED_BY(P) x) { return x[23040]; }
#define H1 100
#define T (10 * 10)
enum { E = 100 };
// expected-error@+1 {{'x[100]' is always out of bounds: 'x' has H1 elements [weavec-safe:index-bound]}}
int p1(const char *WEAVEC_COUNTED_BY(H1) x) { return x[100]; }
// expected-error@+1 {{'x[100]' is always out of bounds: 'x' has T elements [weavec-safe:index-bound]}}
int p2(const char *WEAVEC_COUNTED_BY(T) x) { return x[100]; }
// expected-error@+1 {{'x[100]' is always out of bounds: 'x' has E elements [weavec-safe:index-bound]}}
int p3(const char *WEAVEC_COUNTED_BY(E) x) { return x[100]; }
// expected-error@+1 {{'x[100]' is always out of bounds: 'x' has 100 elements [weavec-safe:index-bound]}}
int p4(const char *WEAVEC_COUNTED_BY(100) x) { return x[100]; }
