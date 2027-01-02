// RFC 0069 §2: what a callee keeps in a caller's struct may be a local whose
// scope ended (`stale-borrow` says so when it compiles, but not of a struct
// that is found at run time): it is placed on the heap, and the read stops.
// RUN: %weavec_cc -O0 -fweavec-safe %s -o %t0 && not --crash %t0 2>&1 | FileCheck %s
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t2 && not --crash %t2 2>&1 | FileCheck %s
// RUN: %weavec_cc -O2 -fno-inline -fweavec-safe %s -o %t3 && not --crash %t3 2>&1 | FileCheck %s
// CHECK: {{^}}xyz{{$}}
// CHECK: {{^}}q{{$}}
// CHECK: weavec: pointer-out-of-bounds at {{.*}}kept-by.c
#include <stdio.h>
#include <string.h>
#include <weavec.h>
struct lexer {
  const char *WEAVEC_BORROWED at;
  const char *WEAVEC_BORROWED end;
};
static void init(struct lexer *lx, const char *s, size_t n) {
  lx->at = s;
  lx->end = s + n;
}
static const char *skip(const char *s) {
  struct lexer lx;
  init(&lx, s, strlen(s));
  return lx.at;
}
static struct lexer *either(struct lexer *a, struct lexer *b, int which) {
  return which != 0 ? a : b;
}
int main(int argc, char **argv) {
  (void)argv;
  setvbuf(stdout, NULL, _IONBF, 0);
  struct lexer lx = {0};
  struct lexer other = {0};
  {
    char b[4];
    strcpy(b, "abc");
    init(either(&lx, &other, argc), b, 3);
  }
  {
    char c[4];
    strcpy(c, "xyz");
    puts(c);
  }
  puts(skip("q"));
  putchar(*lx.at);
  return 0;
}
