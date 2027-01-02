// RFC 0041 amendment 44: a bound may be written as a constant expression of
// literals, macros and enumerators. One that is computed from a parameter or
// a member is an error, whose note says what to write.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// RUN: not %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 %s 2>&1 | FileCheck %s
#include <stddef.h>
#include <weavec.h>
#define N 4
#define PIXELS (W * N)
#define TWICE 1
#undef TWICE
#define TWICE 2
enum { W = 10 };
struct s { char *WEAVEC_COUNTED_BY(N * W) a; char *WEAVEC_SIZED_BY((W + 1) << 1) b; };
int a1(const int *WEAVEC_COUNTED_BY(N * 4) x) { return x[15]; }
// expected-error@+1 {{'x[16]' is always out of bounds: 'x' has N * 4 elements [weavec-safe:index-bound]}}
int a2(const int *WEAVEC_COUNTED_BY(N * 4) x) { return x[16]; }
// expected-error@+1 {{'s->a[40]' is always out of bounds: 'a' has N * W elements [weavec-safe:index-bound]}}
int a3(const struct s *s) { return s->a[39] + s->a[40]; }
int a4(const struct s *s) { return s->b[21]; }
// expected-error@+1 {{'x[11]' is always out of bounds: 'x' has 0x10 - (W / 2) elements [weavec-safe:index-bound]}}
int a5(const int *WEAVEC_COUNTED_BY(0x10 - (W / 2)) x) { return x[10] + x[11]; }
// expected-error@+2 {{'n * m' in the bound names no integer parameter of 'b1' [weavec-safe:bad-annotation]}}
// CHECK: :[[@LINE+1]]:{{.*}}: note: a bound is a parameter or a constant, and is not computed: take the number of elements as a parameter of its own, or leave the bound out, and the program finds it when it runs
void b1(double *WEAVEC_COUNTED_BY(n * m) x, size_t n, size_t m);
// expected-error@+2 {{'k' in the bound names no integer parameter of 'b2' [weavec-safe:bad-annotation]}}
// CHECK: :[[@LINE+1]]:{{.*}}: note: name an integer parameter of the function, an integer literal, a macro that expands to one, or a constant of an enum
void b2(double *WEAVEC_COUNTED_BY(k) x, size_t n);
// expected-error@+2 {{'n + 1' in the bound of field 'x' names no field of the struct [weavec-safe:bad-annotation]}}
// CHECK: :[[@LINE+1]]:{{.*}}: note: a bound is a field, and is not computed
struct b3 { size_t n; int *WEAVEC_COUNTED_BY(n + 1) x; };
// expected-error@+1 {{'TWICE * 2' in the bound names no integer parameter of 'b4' [weavec-safe:bad-annotation]}}
void b4(int *WEAVEC_COUNTED_BY(TWICE * 2) x);
// expected-error@+1 {{'4 - 5' in the bound names no integer parameter of 'b5' [weavec-safe:bad-annotation]}}
void b5(int *WEAVEC_COUNTED_BY(4 - 5) x);
// expected-error@+1 {{'N +' in the bound names no integer parameter of 'b6' [weavec-safe:bad-annotation]}}
void b6(int *WEAVEC_COUNTED_BY(N +) x);
// (The matrix with no declared bound: what the note says.)
void transpose(double *out, const double *in, size_t n, size_t m) {
  for (size_t i = 0; i < n; i++)
    for (size_t j = 0; j < m; j++)
      out[j * n + i] = in[i * m + j];
}
