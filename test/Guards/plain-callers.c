// A safe library whose callers another compiler compiled. RFC 0056 amendment
// 62: bytes on their stack are one string, as bytes with no record are
// elsewhere. RFC 0041 amendment 36: the address of a local may be kept.
// RUN: %weavec_cc -O2 -fweavec-safe -DLIBRARY -c %s -o %t.lib.o
// RUN: %weavec_cc -O2 -fno-weavec -c %s -o %t.main.o
// RUN: %weavec_cc %t.lib.o %t.main.o -o %t
// RUN: %t | FileCheck %s
// RUN: %weavec_cc -O0 -fweavec-safe -DLIBRARY -c %s -o %t.lib0.o
// RUN: %weavec_cc %t.lib0.o %t.main.o -o %t.0
// RUN: %t.0 | FileCheck %s
// RUN: not --crash %t past 2>&1 | FileCheck %s --check-prefix=PAST
// CHECK: hello 1
// CHECK: 7
// CHECK: hello 1
// A `char` of a safe function is one byte, through a pointer to a function too.
// PAST: weavec: pointer-out-of-bounds at {{.*}}plain-callers.c:
#include <stdio.h>
#include <weavec.h>

struct reader {
  const char *text;
};
void show(const char *text);
int count(const char *text);
void reader_set(struct reader *r, const char *WEAVEC_ESCAPES text);
void reader_show(const struct reader *r);
int one(int (*with)(const char *));
int past(const char *text);

#ifdef LIBRARY
void show(const char *text) { puts(text); }
int count(const char *text) {
  int n = 0;
  while (*text) {
    ++text;
    ++n;
  }
  return n;
}
void reader_set(struct reader *r, const char *WEAVEC_ESCAPES text) {
  r->text = text;
}
void reader_show(const struct reader *r) { puts(r->text); }
int past(const char *text) { return text[1]; }
int one(int (*with)(const char *)) {
  char c = 'x';
  return with(&c);
}
#else
int main(int argc, char **argv) {
  char text[32];
  struct reader r;
  (void)argv;
  if (argc > 1)
    return one(past);
  snprintf(text, sizeof text, "hello %d", argc);
  show(text);
  printf("%d\n", count(text));
  fflush(stdout);
  reader_set(&r, text);
  reader_show(&r);
  return 0;
}
#endif
