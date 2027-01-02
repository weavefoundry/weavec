// `return a && f(b);` is read and compiled as an `if` and two `return`s (RFC
// 0041, amendment 51): what it gives, and the order of its calls, stay.
// RUN: %weavec_cc -O0 -w -fno-weavec %s -o %t.c && %t.c > %t.expected
// RUN: %weavec_cc -O0 -w -fweavec-safe %s -o %t.0 && %t.0 > %t.0.out
// RUN: %weavec_cc -O2 -w -fweavec-safe %s -o %t.2 && %t.2 > %t.2.out
// RUN: diff %t.expected %t.0.out
// RUN: diff %t.expected %t.2.out
#include <stdbool.h>
#include <stdio.h>
static int k;
static int f(int x) {
  printf("f%d ", x);
  return x;
}
static _Bool g(int x) {
  printf("g%d ", x);
  return x;
}
static char *p(int x) { return x ? "p" : 0; }
static double d(int x) { return x * 0.5; }
static int a(int x, int y) { return f(x) && f(y); }
static _Bool b(int x, int y) { return f(x) && f(y); }
static long c(int x, int y) { return f(x) || g(y); }
static double e(int x, int y) { return f(x) || d(y); }
static int h(int x, int y) { return x && y && f(7) && g(y); }
static int i(int x, int y) { return f(x) && (f(y) || f(5)); }
static long long j(int x, int y) { return x ? f(y) : 3000000000LL; }
static char *l(int x, int y) { return x ? p(y) : "no"; }
static int m(int x, int y) {
  switch (x) {
  case 1:
    return y && f(3);
  case 2: {
    return y || f(4);
  }
  default:
    return f(x) ? f(1) && f(y) : f(2);
  }
}
static int n(int x, int y) {
  if (x)
    return y && p(y);
  else
    return y || p(x);
}
static unsigned char o(int x, int y) { return x && f(256 * y); }
static _Bool q(int x, int y) { return y ? f(256) : d(x); }
static int r(int x, int y) { return !(x && f(y)); }
int main(void) {
  for (int x = 0; x < 4; x++)
    for (int y = 0; y < 3; y++)
      printf("%d %d %ld %f %d %d %lld %s %d %d %d %d %d\n", a(x, y), b(x, y),
             c(x, y), e(x, y), h(x, y), i(x, y), j(x, y),
             l(x, y) ? l(x, y) : "null", m(x, y), n(x, y), o(x, y), q(x, y),
             r(x, y));
  (void)k;
}
