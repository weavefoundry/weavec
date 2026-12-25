// RFC 0056 amendment 40: a pointer that is null or a call's result, by the
// path (or a loop's previous one), points to as much as the result does. A
// result the function believes to point to one object says nothing of what
// is after it, on one path as on all of them, so the callee asks; a bound
// the function knows goes with the pointer, and its end is checked.
// RUN: %weavec_cc -O0 -fweavec-safe -D_GNU_SOURCE %s -o %t.0
// RUN: %weavec_cc -O2 -fweavec-safe -D_GNU_SOURCE %s -o %t.2
// RUN: %weavec_cc -O2 -fweavec-safe -fweavec-safe-checks=full -D_GNU_SOURCE %s -o %t.full
// RUN: %t.0 | FileCheck %s
// RUN: %t.2 | FileCheck %s
// RUN: %t.full | FileCheck %s
// RUN: not --crash %t.0 local 2>&1 | FileCheck %s --check-prefix=OUT
// RUN: not --crash %t.2 local 2>&1 | FileCheck %s --check-prefix=OUT
// RUN: not --crash %t.full local 2>&1 | FileCheck %s --check-prefix=OUT
// RUN: not --crash %t.0 local heap 2>&1 | FileCheck %s --check-prefix=OUT
// RUN: not --crash %t.2 local heap 2>&1 | FileCheck %s --check-prefix=OUT
// RUN: not --crash %t.0 string heap now 2>&1 | FileCheck %s --check-prefix=STRING
// RUN: not --crash %t.2 string heap now 2>&1 | FileCheck %s --check-prefix=STRING
// CHECK: 14
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

__attribute__((noinline)) static size_t length_of(const char *text) {
  // STRING: weavec: unterminated-string at {{.*}}found-bounds-joined.c:[[@LINE+1]]:
  return strlen(text);
}

__attribute__((noinline)) static void fill(char *to, int n) {
  for (int i = 0; i < n; ++i)
    // OUT: weavec: pointer-out-of-bounds at {{.*}}found-bounds-joined.c:[[@LINE+1]]:
    to[i] = 'x';
}

int main(int argc, char **argv) {
  char *copy = strdup("  one\n two");
  if (!copy)
    return 1;
  char *rest = copy, *row;
  size_t n = 0;
  // The loop's condition joins the row before with this one.
  while (n < 99 && (row = strsep(&rest, "\n")) != NULL) {
    while (*row == ' ')
      row++;
    n += length_of(row);
  }
  const char *name = NULL;
  if (argc > 0)
    name = strrchr(argv[0], '/');
  const char *home = argc > 9 ? NULL : getenv("NOT_A_VARIABLE");
  if (home == NULL)
    home = "nowhere!";
  n += length_of(home) + (name ? length_of(name) > 1000 : 0);
  printf("%zu\n", n);

  char *big = malloc(8);
  if (!big) {
    free(copy);
    return 1;
  }
  char small[4] = "";
  char *to = NULL;
  if (argc == 2)
    to = small;
  else if (argc != 1)
    to = big;
  if (to)
    fill(to, argc > 3 ? 8 : argc == 2 ? 5 : 9);
  if (argc > 3)
    n += length_of(to);
  free(big);
  free(copy);
  return 0;
}
