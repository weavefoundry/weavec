// RFC 0061 amendment 40: the tag of a union that macros test, read and make.

// RUN: rm -rf %t && mkdir -p %t
// RUN: cp %s %t/value.c
// RUN: env WEAVEC_CACHE_DIR=%t/cache %weavec fix %t/value.c -- -std=gnu17
// RUN: grep -v CHECK %t/value.c | FileCheck %s
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe %t/value.c

#include <stdbool.h>
#include <stdio.h>

struct object {
  int id;
};
enum kind { KIND_BOOL, KIND_NIL, KIND_NUMBER, KIND_OBJECT };
struct value {
  enum kind kind;
  union {
    // CHECK: bool boolean WEAVEC_WHEN(KIND_BOOL);
    bool boolean;
    // CHECK: double number WEAVEC_WHEN(KIND_NUMBER);
    double number;
    // CHECK: struct object *object WEAVEC_WHEN(KIND_OBJECT);
    struct object *object;
    // CHECK: } as WEAVEC_TAGGED_BY(kind);
  } as;
};
#define IS_OBJECT(v) ((v).kind == KIND_OBJECT)
#define AS_OBJECT(v) ((v).as.object)
#define AS_BOOL(v) ((v).as.boolean)
#define AS_NUMBER(v) ((v).as.number)
#define BOOL_VALUE(b) ((struct value){KIND_BOOL, {.boolean = b}})
#define NIL_VALUE ((struct value){KIND_NIL, {.number = 0}})
#define NUMBER_VALUE(n) ((struct value){KIND_NUMBER, {.number = n}})

static bool same_object(struct value a, int id) {
  return IS_OBJECT(a) && AS_OBJECT(a)->id == id;
}
static bool truth(struct value v) {
  if (v.kind == KIND_BOOL)
    return AS_BOOL(v);
  return v.kind != KIND_NIL;
}
int main(void) {
  struct value all[] = {BOOL_VALUE(true), NIL_VALUE, NUMBER_VALUE(2.5)};
  for (int i = 0; i < 3; ++i)
    printf("%d %d\n", truth(all[i]), same_object(all[i], 1));
  if (all[2].kind == KIND_NUMBER)
    printf("%g\n", AS_NUMBER(all[2]));
  return 0;
}
