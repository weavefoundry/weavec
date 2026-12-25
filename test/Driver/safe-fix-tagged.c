// RFC 0054 §3.4: the tests that a union's members are read under are seen where
// the read is an argument of a macro, as `printf` is one in an optimized
// compile. RFC 0047 §7: what is left after `weavec fix` is what `weavec check`
// finds, the errors of tagged unions among it.
// RUN: rm -rf %t && mkdir -p %t && cp %s %t/f.c
// RUN: %weavec fix %t/f.c -- -O2 | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --input-file=%t/f.c
// RUN: not %weavec check %t/f.c -- -O2 | FileCheck %s --check-prefix=LEFT
// FIX: 1 error before, 1 after
// LEFT: error: 'count' has no 'WEAVEC_WHEN': no value of 'kind' is for it [weavec-safe:union-pointer]
// LEFT: 1 error from
#include <stdio.h>

int show(const char *format, ...) __attribute__((format(printf, 1, 2)));
#define SHOW(...) show(__VA_ARGS__)

enum kind { NUMBER, TEXT, COUNT };
struct value {
  enum kind kind;
  union {
    // CHECK: {{^}}    double number WEAVEC_WHEN(NUMBER);
    double number;
    // CHECK: {{^}}    const char *text WEAVEC_WHEN(TEXT);
    const char *text;
    // CHECK: {{^}}    int count;
    int count;
    // CHECK: {{^}}  } as WEAVEC_TAGGED_BY(kind);
  } as;
};
void print(const struct value *v) {
  if (v->kind == NUMBER)
    SHOW("%g\n", v->as.number);
  else if (v->kind == TEXT)
    SHOW("%s\n", v->as.text);
}
int count(const struct value *v) { return v->as.count; }
