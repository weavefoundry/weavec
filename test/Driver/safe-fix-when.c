// RFC 0054 amendment 45: two files use one member of a union under other values
// of its tag: the fixer writes one WEAVEC_WHEN with both.
// RUN: rm -rf %t && split-file %s %t
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix a.c b.c -- -fweavec-safe | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --input-file=%t/value.h --check-prefix=WRITTEN
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec check a.c b.c
// RUN: %weavec_cc -fweavec-safe -c %t/both.c -o %t/both.o
// FIX: errors before, 0 after
// WRITTEN: struct obj *obj WEAVEC_WHEN(TEXT, TABLE);

//--- a.c
#include "value.h"
struct value text(struct obj *WEAVEC_ESCAPES o) {
  return (struct value){.kind = TEXT, .as.obj = o};
}
int marked(struct value v) { return v.kind == TEXT ? v.as.obj->marked : 0; }

//--- b.c
#include "value.h"
struct value table(struct obj *WEAVEC_ESCAPES o) {
  return (struct value){.kind = TABLE, .as.obj = o};
}
int count(struct value v) { return v.kind == TABLE ? v.as.obj->marked : 0; }

//--- value.h
#include <weavec.h>
enum kind { NIL, NUMBER, TEXT, TABLE, CLOSURE };
struct obj { int marked; };
struct value {
  enum kind kind;
  union { double number; struct obj *obj; } as;
};

//--- both.c
// (Two on one member say both.)
#include <weavec.h>
enum kind { NIL, NUMBER, TEXT, TABLE };
struct obj { int marked; };
struct value {
  enum kind kind;
  union {
    double number WEAVEC_WHEN(NUMBER);
    struct obj *obj WEAVEC_WHEN(TEXT) WEAVEC_WHEN(TABLE);
  } as WEAVEC_TAGGED_BY(kind);
};
int marked(struct value v) {
  return v.kind == TABLE || v.kind == TEXT ? v.as.obj->marked : 0;
}
int number(struct value v) { return v.kind == NUMBER ? (int)v.as.number : 0; }
