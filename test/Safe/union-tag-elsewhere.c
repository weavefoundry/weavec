// A union whose tag is in another object: the note says to keep a copy beside
// the union (RFC 0061, amendment 107).
// RUN: not %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe %s 2>&1 | FileCheck %s
#include <weavec.h>
enum kind { NUMBER, TEXT };
struct option {
  enum kind kind;
};
struct value {
  const struct option *of;
  union {
    const char *WEAVEC_NULL_TERMINATED text;
    long number;
  } as;
};
struct cell {
  const struct option *of;
  int type;
  union {
    const char *WEAVEC_NULL_TERMINATED text;
    long number;
  } as;
};
char first(const struct value *v) {
  // CHECK: union-tag-elsewhere.c:[[@LINE+2]]:{{[0-9]+}}: error: reading union member 'text' may reinterpret another member's bytes as a pointer [weavec-safe:union-pointer]
  // CHECK: note: if 'of->kind' tells which member is live, keep a copy of it in 'struct value', beside the union: 'WEAVEC_TAGGED_BY(kind)' names a field of the same struct, and 'WEAVEC_WHEN(…)' on the members its values
  return v->of->kind == TEXT ? v->as.text[0] : 0;
}
char second(const struct cell *v) {
  // CHECK: union-tag-elsewhere.c:[[@LINE+2]]:{{[0-9]+}}: error: reading union member 'text' may reinterpret another member's bytes as a pointer [weavec-safe:union-pointer]
  // CHECK: note: say which field tells which member is live
  return v->of->kind == TEXT ? v->as.text[0] : 0;
}
