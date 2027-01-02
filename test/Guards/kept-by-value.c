// RFC 0069 amendment 1, RFC 0048 §4: a local whose address a struct holds is
// placed on the heap where the struct is stored in a caller's.
// RUN: %weavec_cc -O2 -g -fweavec-safe %s -o %t
// RUN: not --crash %t 2>&1 | FileCheck %s
// RUN: not --crash %t 1 2>&1 | FileCheck %s
// RUN: not --crash %t 1 2 2>&1 | FileCheck %s
// CHECK: weavec: pointer-out-of-bounds at {{.*}}kept-by-value.c:
// CHECK: the block was released
#include <stdio.h>
#include <weavec.h>
struct source { int n; const char *WEAVEC_BORROWED user; };
struct decoder { struct source src; int n; };
__attribute__((noinline)) static void f1(struct decoder *d) { char t[8] = "secret"; d->src = (struct source){1, t}; }
__attribute__((noinline)) static void f2(struct decoder *d) { char t[8] = "secret"; *d = (struct decoder){{1, t}, 2}; }
__attribute__((noinline)) static int clobber(int n);
__attribute__((noinline)) static void f3(struct decoder *d) { char t[8] = "secret"; d->src.user = t; clobber(1); }
__attribute__((noinline)) static int clobber(int n) { volatile char z[64]; for (int i = 0; i < 64; i++) z[i] = (char)(n + i); return z[5]; }
int main(int c, char **v) { struct decoder d = {0}; (void)v; if (c == 1) f1(&d); else if (c == 2) f2(&d); else f3(&d); clobber(65); fprintf(stderr, "%d\n", d.src.user[0]); return 0; }
