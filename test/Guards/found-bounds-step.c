// RFC 0056 amendment 45: a pointer in memory that is stepped where it is
// (`l->p++`) arrives there, as one read to a local does: its bound is asked
// for and not taken from the bytes the program happened to read through it.
// RUN: %weavec_cc -O0 -fweavec-safe %s -o %t.0 && %t.0
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t.2 && %t.2
// RUN: %weavec_cc -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t.full
// RUN: %t.full
// RUN: not --crash %t.0 past 2>&1 | FileCheck %s
// RUN: not --crash %t.2 past 2>&1 | FileCheck %s
#include <stddef.h>
#include <weavec.h>

struct lexer {
  const char *p;
  int *numbers;
  int calls;
};

__attribute__((noinline)) static void spaces(struct lexer *l) {
  while (*l->p == ' ')
    l->p++;
}
__attribute__((noinline)) static char next(struct lexer *l) {
  return *l->p++;
}
__attribute__((noinline)) static void skip(struct lexer *l, int n) {
  l->p += n;
  ++l->numbers;
  l->numbers -= 1;
  *l->numbers++ += 4;
}
static struct lexer *once(struct lexer *l WEAVEC_LIFETIMEBOUND) {
  l->calls++;
  return l;
}
__attribute__((noinline)) static void walk(struct lexer *l) {
  for (int i = 0; i < 100; i++) {
    // CHECK: weavec: {{pointer-out-of-bounds|bounds-conversion}} at
    // {{.*}}found-bounds-step.c:[[@LINE+1]]:
    *l->numbers++ = i;
  }
}
// A parameter that only its steps read.
__attribute__((noinline)) static int sum(const int *p, size_t n) {
  int all = 0;
  while (n--)
    all += *p++;
  return all;
}
__attribute__((noinline)) static void fill(unsigned char *p,
                                           const unsigned char *from, int n) {
  for (; n > 0; n -= 2) {
    *p++ = *from++;
    *++p = *from++;
  }
}
__attribute__((noinline)) static int back(const int *p, int n) {
  int all = 0;
  const int *end = p + n;
  while (n--)
    all = all * 10 + *--end;
  return all;
}

int main(int argc, char **argv) {
  (void)argv;
  int numbers[3] = {1, 2, 3};
  struct lexer l = {.p = "   (12", .numbers = numbers};
  spaces(&l);
  if (next(&l) != '(' || *l.p != '1')
    return 1;
  skip(&l, 1);
  if (*l.p != '2' || numbers[0] != 5 || *l.numbers != 2)
    return 2;
  // The place is evaluated once.
  once(&l)->p++;
  if (l.calls != 1 || *l.p != '\0')
    return 3;
  const int four[4] = {1, 2, 3, 4};
  unsigned char to[7] = {0};
  fill(to, (const unsigned char *)"abcd", 4);
  if (sum(four, 4) != 10 || back(four, 4) != 4321 || to[0] != 'a' ||
      to[2] != 'b' || to[3] != 'c' || to[5] != 'd')
    return 4;
  if (argc > 1)
    walk(&l);
  return 0;
}
