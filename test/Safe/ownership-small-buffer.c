// RFC 0043 amendment 92: a local that points to an array of the function's own,
// or owns a block when that is too small.
// RUN: %weavec_cc -fsyntax-only -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// RUN: %weavec_cc -O2 -DRUN %s -o %t && %t | FileCheck %s
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

WEAVEC_SAFE_FILE;

static int sum(const char *WEAVEC_NULL_TERMINATED text) {
  char small[8], *copy = small;
  size_t n = strlen(text) + 1;
  if (n > sizeof small) {
    copy = malloc(n);
    if (!copy)
      return -1;
  }
  for (size_t i = 0; i < n; i++)
    copy[i] = text[i];
  int total = 0;
  for (size_t i = 0; i < n; i++)
    total += copy[i];
  if (copy != small)
    free(copy);
  return total;
}
static int assigned(int n) {
  int small[4];
  int *all;
  if (n <= 4)
    all = small;
  else if ((all = calloc((size_t)n, sizeof *all)) == NULL)
    return -1;
  int total = 0;
  for (int i = 0; i < n; i++) {
    all[i] = i;
    total += all[i];
  }
  if (small != all) {
    free(all);
  }
  return total;
}
int main(void) {
  // CHECK: 294 1160 6 45
  printf("%d %d %d %d\n", sum("abc"), sum("hello, world"), assigned(4),
         assigned(10));
}

#ifndef RUN
void untested(size_t n) {
  char small[8], *p = small;
  if (n > sizeof small)
    p = malloc(n);
  free(p); // expected-error {{'p' may point to 'small' here, which is no block of the heap [weavec-safe:owner-source]}}
}
void wrong(size_t n) {
  char small[8], *p = small;
  if (n > sizeof small)
    p = malloc(n);
  if (p == small)
    free(p); // expected-error {{'p' may point to 'small' here, which is no block of the heap [weavec-safe:owner-source]}}
} // expected-error {{'p' goes out of scope while it may still own its block, when 'p == small' is false [weavec-safe:owner-leak]}}
void left(size_t n) {
  char small[8], *p = small;
  if (n > sizeof small)
    p = malloc(n);
  if (p)
    p[0] = 0;
} // expected-error {{'p' goes out of scope while it may still own its block [weavec-safe:owner-leak]}}
char *WEAVEC_OWNED given(size_t n) {
  char small[8], *p = small;
  if (n > sizeof small)
    p = malloc(n);
  return p; // expected-error {{'p' may point to 'small' here, which is no block of the heap [weavec-safe:owner-source]}}
}
void said(void) {
  char small[8];
  char *WEAVEC_OWNED p = small; // expected-error {{[weavec-safe:owner-source]}}
  free(p);
}
#endif
