// RFC 0064 §4: a struct with owners that is passed by value and only lent: the
// caller keeps them, and the function may count a share of each.
// RUN: not %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 %s 2>&1 | FileCheck %s --implicit-check-not=error:
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
enum kind { NUM, STR, NIL };
struct str {
  int WEAVEC_REFCOUNT refs;
  char *WEAVEC_OWNED s;
};
struct value {
  enum kind kind;
  union {
    double num WEAVEC_WHEN(NUM);
    struct str *WEAVEC_OWNED str WEAVEC_WHEN(STR);
  } as WEAVEC_TAGGED_BY(kind);
};
struct vm {
  struct value stack[8];
  int top;
};
struct plain {
  char *WEAVEC_OWNED s;
};
void show(struct value WEAVEC_BORROWED v) {
  if (v.kind == STR)
    puts(v.as.str->s);
}
struct value retain(struct value WEAVEC_BORROWED v) {
  if (v.kind == STR)
    v.as.str->refs++;
  return v;
}
void release(struct value v) {
  if (v.kind == STR && --v.as.str->refs == 0) {
    free(v.as.str->s);
    free(v.as.str);
  }
}
void push(struct vm *m, struct value v) {
  if (m->top < 0 || m->top >= 8)
    abort();
  m->stack[m->top++] = v;
}
struct value pop(struct vm *m) {
  struct value v = m->stack[--m->top];
  m->stack[m->top] = (struct value){NIL};
  return v;
}
void dup(struct vm *m) {
  push(m, retain(m->stack[m->top - 1]));
}
void print_top(struct vm *m) {
  struct value v = pop(m);
  show(v);
  release(v);
}
void show_all(struct vm *m) {
  for (int i = 0; i < m->top && i < 8; i++)
    show(m->stack[i]);
}
size_t plain_len(struct plain WEAVEC_BORROWED p) {
  return strlen(p.s);
}
void b1(struct vm *m, struct value WEAVEC_BORROWED v) {
  // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'v' is lent for this call, and 'v.as.str' is moved to 'push' as an owner [weavec-safe:owner-source]
  push(m, v);
}
struct value b2(struct value WEAVEC_BORROWED v) {
  // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'v' is lent for this call, and 'v.as.str' is returned as an owner [weavec-safe:owner-source]
  return v;
}
void b3(struct value WEAVEC_BORROWED v) {
  // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'v' is lent for this call, and 'v.as.str' is moved to 'release' as an owner [weavec-safe:owner-source]
  release(v);
}
void b4(struct vm *m) {
  // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: the result of 'pop' holds owners, and 'show' only borrows it [weavec-safe:owner-leak]
  show(pop(m));
}
void b5(struct vm *m) {
  struct value v = pop(m);
  release(v);
  // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'v' is lent to 'show' while 'v.as.str' was moved out of it and not assigned [weavec-safe:owner-moved]
  show(v);
}
void b6(struct plain WEAVEC_BORROWED p) {
  // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'p.s' is released by 'free' and is not an owner [weavec-safe:owner-source]
  free(p.s);
}
struct plain b7(struct plain WEAVEC_BORROWED p) {
  // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'p' is lent for this call, and 'p.s' is returned as an owner [weavec-safe:owner-source]
  return p;
}
struct str *WEAVEC_OWNED b8(struct value WEAVEC_BORROWED v) {
  // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: the result of 'b8' is an owner and 'v.as.str' is a reference, not an owner [weavec-safe:owner-source]
  return v.kind == STR ? v.as.str : NULL;
}
void b9(struct value WEAVEC_BORROWED v) {
  if (v.kind == STR)
    v.as.str = NULL;
}
