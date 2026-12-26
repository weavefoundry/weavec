// RFC 0064 amendment 9: objects that are never released, whose count is a
// number that no count reaches.
// RUN: split-file %s %t
// RUN: %weavec_cc -O0 -fweavec-safe %t/good.c -o %t/good.0
// RUN: env WEAVEC_RT_LEAKS=1 %t/good.0
// RUN: %weavec_cc -O2 -fweavec-safe %t/good.c -o %t/good.2
// RUN: env WEAVEC_RT_LEAKS=1 %t/good.2
// RUN: not %weavec_cc -fweavec-safe -fsyntax-only %t/bad.c 2>&1 | FileCheck %t/bad.c

//--- good.c
#include <stdlib.h>
#include <weavec.h>
#define IMMORTAL ((size_t)-1)
struct value { int type; size_t WEAVEC_REFCOUNT refs; long i; };
static struct value none = {0, IMMORTAL, 0};
struct value *WEAVEC_OWNED value_none(void) { return &none; }
struct value *WEAVEC_OWNED value_true(void) {
  static struct value yes = {.type = 1, .refs = IMMORTAL};
  return &yes;
}
struct value *WEAVEC_OWNED value_new(long i) {
  struct value *v = malloc(sizeof *v);
  if (!v) return NULL;
  v->type = 2; v->refs = 1; v->i = i;
  return v;
}
struct value *WEAVEC_OWNED value_ref(struct value *v) {
  if (v && v->refs != IMMORTAL) ++v->refs;
  return v;
}
void value_unref(struct value *WEAVEC_OWNED v) {
  if (v && v->refs != IMMORTAL && --v->refs == 0) free(v);
}
static inline void unref2(struct value *WEAVEC_OWNED v) {
  if (!v || v->refs == IMMORTAL) return;
  if (--v->refs == 0) free(v);
}
struct list { struct value *WEAVEC_OWNED items[4]; int n; };
void list_put(struct list *l, struct value *v) {
  if (l->n < 4) l->items[l->n++] = value_ref(v);
}
void list_nones(struct list *l) {
  for (int i = 0; i < 4; i++) { value_unref(l->items[i]); l->items[i] = &none; }
}
int main(void) {
  struct list l = {0};
  struct value *a = value_new(7), *n = value_none();
  list_put(&l, a); list_put(&l, n); list_put(&l, a);
  value_unref(a); unref2(n);
  long sum = 0;
  for (int i = 0; i < l.n; i++) sum += l.items[i]->i;
  for (int i = 0; i < l.n; i++) { unref2(l.items[i]); l.items[i] = NULL; }
  list_nones(&l);
  for (int i = 0; i < 4; i++) { unref2(l.items[i]); l.items[i] = NULL; }
  return sum == 14 ? 0 : 1;
}

//--- bad.c
#include <stdlib.h>
#include <weavec.h>
struct value {
  size_t WEAVEC_REFCOUNT refs;
  long i;
};
static struct value one = {1, 0};
struct value *WEAVEC_OWNED starts_with_one(void) {
  // CHECK: [[#@LINE+1]]:10: error: the result of 'starts_with_one' is an owner and '&one' is the address of an object, not a block to release [weavec-safe:owner-source]
  return &one;
  // CHECK: note: allocate the object ('malloc') to give it an owner, or, if it is never released, let its count start at a number that no count reaches ('-1') and test for it before each step
}
void not_when_two(struct value *WEAVEC_OWNED v) {
  if (v && v->refs != 2 && --v->refs == 0)
    free(v);
  // CHECK: [[#@LINE+1]]:1: error: returning while 'v' may still own its block [weavec-safe:owner-leak]
}
struct value *WEAVEC_OWNED not_when_seven(struct value *v) {
  if (v->refs != 7)
    ++v->refs;
  // CHECK: [[#@LINE+1]]:10: error: the result of 'not_when_seven' is an owner and 'v' is borrowed for this call [weavec-safe:owner-source]
  return v;
}
void forgets_the_others(struct value *WEAVEC_OWNED v) {
  if (v->refs == (size_t)-1)
    return;
  // CHECK: [[#@LINE+1]]:1: error: returning while 'v' may still own its block [weavec-safe:owner-leak]
}
long reads_after(struct value *WEAVEC_OWNED v) {
  if (v->refs != (size_t)-1 && --v->refs == 0)
    free(v);
  // CHECK: [[#@LINE+1]]:10: error: 'v' is used after it may have been given up by '--v->refs' [weavec-safe:owner-moved]
  return v->i;
}
// The test may be written with an order.
void unref_ordered(struct value *WEAVEC_OWNED v) {
  if (v->refs < 0x40000000 && --v->refs == 0)
    free(v);
}
// CHECK-NOT: error:
