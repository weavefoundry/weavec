// RFC 0042 amendment 26: a pointer moved from a string's end is compared
// with the string's object, or with the whole string where only its length is
// known, before the start and past the terminator, in every build.
// RUN: %weavec_cc -O0 -fweavec-safe %s -o %t.0
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t.2
// RUN: %weavec_cc -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t.full
// RUN: %t.0 && %t.2 && %t.full
// RUN: not --crash %t.0 under 2>&1 | FileCheck %s --check-prefix=UNDER
// RUN: not --crash %t.2 under 2>&1 | FileCheck %s --check-prefix=UNDER
// RUN: not --crash %t.full under 2>&1 | FileCheck %s --check-prefix=UNDER
// RUN: not --crash %t.0 over over 2>&1 | FileCheck %s --check-prefix=OVER
// RUN: not --crash %t.2 over over 2>&1 | FileCheck %s --check-prefix=OVER
// RUN: not --crash %t.full over over 2>&1 | FileCheck %s --check-prefix=OVER
// RUN: %weavec_cc -O0 -fweavec-safe -fweavec-safe-checks=bounds -S -emit-llvm %s -o - | FileCheck %s --check-prefix=IR
#include <string.h>
#include <weavec.h>
#define STRING const char *WEAVEC_NULL_TERMINATED

// The spaces skipped, then those at the end; a string of spaces is read
// before its start if nothing stops the loop, and stops at its object's.
__attribute__((noinline)) static size_t trimmed(STRING text, int stop) {
  while (*text == ' ')
    text++;
  const char *end = text + strlen(text);
  // UNDER: weavec: pointer-out-of-bounds at {{.*}}string-ends.c:[[@LINE+1]]:
  while ((!stop || end > text) && end[-1] == ' ')
    end--;
  return (size_t)(end - text);
}

__attribute__((noinline)) static char past(STRING text, size_t by) {
  const char *end = text + strlen(text);
  end += by;
  // OVER: weavec: pointer-out-of-bounds at {{.*}}string-ends.c:[[@LINE+1]]:
  return *end;
}

// One access is after the length, the other is not: each has its check.
__attribute__((noinline)) static int one_way(STRING s, size_t i, int c) {
  const char *p = s + 1;
  if (c) {
    size_t n = strlen(s);
    p = s + i % n;
  }
  return *p;
}

// A position a library call found is one: nothing scans the string for it.
// IR-LABEL: define {{.*}}@words.weavec.safe
// IR-NOT: call {{.*}}@__weavec_rt_guard
// IR: ret i32
int words(STRING s);
int words(STRING s) {
  int n = 0;
  while (*s) {
    s += strspn(s, " ");
    size_t word = strcspn(s, " ");
    n += word != 0;
    s += word;
  }
  return n;
}

int main(int argc, char **argv) {
  (void)argv;
  char spaces[24] = "   ";
  if (argc == 2)
    return (int)trimmed(spaces, 0);
  if (argc == 3)
    return past("abc", 2);
  return trimmed("  a b  ", 1) != 3 || trimmed("   ", 1) != 0 ||
         past("abc", 0) != 0 || one_way("abc", 5, 1) != 'c' ||
         one_way("abc", 5, 0) != 'b' || words(" a bc  d ") != 3;
}
