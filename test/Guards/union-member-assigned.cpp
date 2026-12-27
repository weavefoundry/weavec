// RFC 0054 amendment 41: a member that is a struct is assigned and copied as
// in C, under a comparison of the tag.
// RUN: %weavec_cxx -std=c++20 -g -O2 -w -fweavec-safe %s -o %t
// RUN: not --crash %t 2>&1 | FileCheck --check-prefix=COPY %s
// RUN: not --crash %t store 2>&1 | FileCheck --check-prefix=STORE %s
// COPY: weavec: union-member at {{.*}}: 'pair' read while 'kind' is 1
// STORE: weavec: union-member at {{.*}}: 'pair' {{.*}} while 'kind' is 1
#include <cstdio>
#include <weavec.h>
struct Pair { const long *p; long n; };
struct T {
  int kind = 0;
  union { Pair pair WEAVEC_WHEN(0); long n WEAVEC_WHEN(1); } u WEAVEC_TAGGED_BY(kind) = {};
};
[[gnu::noinline]] void put(T &t, const Pair &q) { t.u.pair = q; }
[[gnu::noinline]] Pair get(const T &t) { Pair r; r = t.u.pair; return r; }
int main(int argc, char **argv) {
  static const long v = 5; T t; t.kind = 0; put(t, Pair{&v, 2});
  std::printf("%ld\n", *get(t).p);
  t.kind = 1;
  t.u.n = 7;
  if (argc > 1) put(t, Pair{}); else get(t);
}
