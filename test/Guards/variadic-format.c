// RFC 0041 amendment 26: the strings a safe function passes through a
// function with a `format` attribute are checked where the library reads
// them, wherever they are; the arguments arrive as the caller gave them.
// RUN: %weavec_cc -O0 -fweavec-safe %s -o %t.0
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t.2
// RUN: %weavec_cc -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t.full
// RUN: %t.0 | FileCheck %s --check-prefix=OK
// RUN: %t.2 | FileCheck %s --check-prefix=OK
// RUN: %t.full | FileCheck %s --check-prefix=OK
// RUN: not --crash %t.0 heap 2>&1 | FileCheck %s --check-prefix=STRING
// RUN: not --crash %t.2 heap 2>&1 | FileCheck %s --check-prefix=STRING
// RUN: not --crash %t.0 local 2>&1 | FileCheck %s --check-prefix=STRING
// RUN: not --crash %t.2 local 2>&1 | FileCheck %s --check-prefix=STRING
// RUN: not --crash %t.full local 2>&1 | FileCheck %s --check-prefix=STRING
// RUN: not --crash %t.2 small 2>&1 | FileCheck %s --check-prefix=SMALL
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
#define FORMAT const char *WEAVEC_NULL_TERMINATED

struct text { char *WEAVEC_COUNTED_BY(cap) data; size_t cap; size_t used; };

__attribute__((format(printf, 1, 2), noinline)) static void
message(FORMAT format, ...) {
  va_list args;
  va_start(args, format);
  // STRING: weavec: unterminated-string at {{.*}}variadic-format.c:[[@LINE+1]]:
  vprintf(format, args);
  va_end(args);
}
__attribute__((format(printf, 3, 4), noinline)) static int
append(struct text *t, size_t room, FORMAT format, ...) {
  va_list args;
  va_start(args, format);
  // SMALL: weavec: {{.*}} at {{.*}}variadic-format.c:[[@LINE+1]]:
  int n = vsnprintf(t->data + t->used, room, format, args);
  va_end(args);
  if (n > 0)
    t->used += (size_t)n;
  return n;
}
__attribute__((noinline)) static void local(void) {
  char name[4];
  memset(name, 'n', sizeof name);
  message("<%s>\n", name);
}
int main(int argc, char **argv) {
  const char *what = argc > 1 ? argv[1] : "";
  char *data = calloc(1, 16);
  if (data == NULL)
    return 1;
  struct text t = {.data = data, .cap = 16};
  if (strcmp(what, "heap") == 0) {
    memset(data, 'x', 16);
    message("%d %s\n", 1, data);
  } else if (strcmp(what, "local") == 0) {
    local();
  } else if (strcmp(what, "small") == 0) {
    append(&t, 40, "%030d", 7);
  } else {
    // OK: 1 2.5 three 4 c 60000000000
    message("%d %.1f %s %zu %c %lld\n", 1, 2.5, "three", (size_t)4, 'c',
            60000000000LL);
    append(&t, 16, "%s=%d;", "a", 1);
    append(&t, 16 - t.used, "%.*s", 2, "bcd");
    // OK-NEXT: a=1;bc 6
    message("%s %zu\n", t.data, t.used);
  }
  free(data);
  return 0;
}
