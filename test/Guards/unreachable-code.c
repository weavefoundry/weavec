// Code that no path reaches, which is still there without optimization, asks
// for no bound and has no guard.
// RUN: %weavec_cc -O0 -fweavec-safe %s -o %t && %t | FileCheck %s
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t && %t | FileCheck %s
// RUN: %weavec_cc -O0 -fweavec-safe -fweavec-safe-checks=full %s -o %t && %t | FileCheck %s
// RUN: %weavec_cc -O0 %s -o %t && %t | FileCheck %s
#include <stdio.h>

static int count(const char *text, char c) {
  int n = 0;
  do {
    if (1)
      return n;
    n += text[0] == c;
  } while (*text != '\0' && (*text++ == c || c == '.'));
  return n;
}
static int last(const int *values, int n) {
  if (n > 0)
    return values[n - 1];
  return 0;
  for (int i = 0; i < n; i++)
    n += values[i];
  return n + values[0];
}
static int sum(int **rows, int n) {
  int total = 0;
  for (int i = 0; i < n; i++)
    total += rows[i][0];
  return total;

fail:
  while (n > 0) {
    total += rows[--n][0];
    rows[n] = NULL;
  }
  return total;
}

int main(void) {
  int one = 1, two = 2;
  int *rows[] = {&one, &two};
  // CHECK: sum 3
  printf("sum %d\n", sum(rows, 2));
  int values[] = {1, 2, 3};
  // CHECK: 0 3
  printf("%d %d\n", count("a.b", '.'), last(values, 3));
  return 0;
}
