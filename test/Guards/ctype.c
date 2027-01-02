// RFC 0057 amendment 25: glibc's macros of <ctype.h> index the library's own
// table, from -128 to 255: a safe function's index is compared with that,
// which the table row of `__ctype_b_loc` says (`ptr:table`). The table is in
// no image WeaveC compiled, so its extent could not be found, and every such
// index had stopped. (Where the macros are calls, the calls are made.)
// RUN: %weavec_cc -O0 -fweavec-safe %s -o %t
// RUN: %t | FileCheck %s
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t
// RUN: %t | FileCheck %s
// RUN: %weavec_cc -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t
// RUN: %t | FileCheck %s
// RUN: %if host-linux %{ not --crash %t 1 2>&1 | FileCheck %s --check-prefix=PAST %}
#include <ctype.h>
#include <stdio.h>
#include <weavec.h>

static int classes(int c) {
  return (isspace(c) != 0) + 2 * (isdigit(c) != 0) + 4 * (isupper(c) != 0);
}

// `toupper` is a macro over a table too where the compiler optimizes.
static void shout(char *WEAVEC_COUNTED_BY(size) text, int size) {
  for (int i = 0; i < size; ++i)
    text[i] = (char)toupper((unsigned char)text[i]);
}

int main(int argc, char **argv) {
  (void)argv;
  // CHECK: 1 2 4 0
  printf("%d %d %d %d\n", classes(' '), classes('7'), classes('W'),
         classes(EOF));
  // glibc allows the negative values a plain `char` may have.
  // CHECK-NEXT: 0 0
  printf("%d %d\n", classes(-128), classes(255));
  char text[] = "weave";
  shout(text, 5);
  // CHECK-NEXT: WEAVE e
  printf("%s %c\n", text, tolower(text[1]));
  // PAST: weavec: pointer-out-of-bounds at {{.*}}ctype.c:[[@LINE-21]]:{{[0-9]+}}: read of 2 bytes at 0x{{[0-9a-f]+}}
  return argc > 1 ? classes(0x263a) : 0;
}
