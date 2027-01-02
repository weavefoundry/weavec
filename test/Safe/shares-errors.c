// RFC 0064 §2, §3: a share too few, one too many, a test that is missing or
// wrong, a use after the share was given up, and other changes of the count.
// RUN: not %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 %s 2>&1 | FileCheck %s --implicit-check-not=error:
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
struct obj {
  int WEAVEC_REFCOUNT refs;
  char *WEAVEC_OWNED name;
};
struct holder {
  struct obj *WEAVEC_OWNED obj;
  struct obj *seen;
};
void obj_unref(struct obj *WEAVEC_OWNED o) {
  if (--o->refs == 0) {
    free(o->name);
    free(o);
  }
}
struct obj *WEAVEC_OWNED obj_ref(struct obj *o) {
  o->refs++;
  return o;
}
struct obj *WEAVEC_OWNED m1(struct obj *o) {
  // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: the result of 'm1' is an owner and 'o' is borrowed for this call [weavec-safe:owner-source]
  return o;
}
void m2(struct obj *o) {
  // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'o->refs++' counts a share of 'o' that no owner takes before 'm2' returns [weavec-safe:owner-count]
  o->refs++;
}
void m3(struct obj *WEAVEC_OWNED o) {
  // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: '--o->refs' may give up the last share of 'o', and nothing releases the block then [weavec-safe:owner-count]
  --o->refs;
}
void m4(struct obj *WEAVEC_OWNED o) {
  if (--o->refs == 0)
    // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'o->name' may still own its block when 'o' is released [weavec-safe:owner-leak]
    free(o);
}
void m5(struct obj *o) {
  // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: '--o->refs' gives up a share, and 'o' is not an owner [weavec-safe:owner-source]
  if (--o->refs == 0) {
    free(o->name);
    // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'o' is released by 'free' and is not an owner [weavec-safe:owner-source]
    free(o);
  }
// CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'o->name' is left moved when 'm5' returns [weavec-safe:owner-moved]
}
void m6(struct holder *h, struct obj *o) {
  obj_unref(h->obj);
  // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'h->obj' is an owner and 'o' is borrowed for this call [weavec-safe:owner-source]
  h->obj = o;
}
void m7(struct holder *h, struct obj *o) {
  obj_unref(h->obj);
  h->obj = o;
  // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'o->refs += 2' counts a share of 'o' that no owner takes before 'm7' returns [weavec-safe:owner-count]
  o->refs += 2;
}
void m8(struct holder *h) {
  // CHECK-DAG: [[@LINE+2]]:{{[0-9]+}}: error: 'h->obj' is released by 'free', and it is one share of its block: others may have one [weavec-safe:owner-count]
  // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'h->obj->name' may still own its block when 'h->obj' is released [weavec-safe:owner-leak]
  free(h->obj);
  h->obj = NULL;
}
struct obj *WEAVEC_OWNED m9(void) {
  struct obj *o = calloc(1, sizeof *o);
  if (!o)
    abort();
  // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: the new block of 'o' is returned before its count is set [weavec-safe:owner-count]
  return o;
}
int m10(struct obj *o) {
  struct obj *mine = obj_ref(o);
  obj_unref(mine);
  // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'mine' is used after it was moved to 'obj_unref' [weavec-safe:owner-moved]
  return mine->refs;
}
void m11(struct obj *o) {
  struct obj *mine = obj_ref(o);
  // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'mine->name' is assigned over while it may still own its block [weavec-safe:owner-leak]
  mine->name = NULL;
// CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'mine' goes out of scope while it may still own its block [weavec-safe:owner-leak]
}
void m12(struct obj *o) {
  struct obj *mine = obj_ref(o);
  obj_unref(mine);
  // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'mine' is used after it was moved to 'obj_unref' [weavec-safe:owner-moved]
  obj_unref(mine);
}
void m13(struct obj *o, int n) {
  // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'o->refs' counts owners, and this changes it in a way that says nothing of them [weavec-safe:owner-count]
  o->refs += n;
}
void m14(struct obj *o, int **p) {
  // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'o->refs' counts owners, and this changes it in a way that says nothing of them [weavec-safe:owner-count]
  *p = &o->refs;
}
void m15(struct obj *o) {
  // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'o->refs' counts owners, and this changes it in a way that says nothing of them [weavec-safe:owner-count]
  o->refs *= 2;
}
struct obj *WEAVEC_OWNED m16(struct obj *o, int c) {
  if (c)
    // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'o->refs++' counts a share of 'o' that no owner takes on some path before 'm16' returns [weavec-safe:owner-count]
    o->refs++;
  // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: the result of 'm16' is an owner and 'o' is borrowed for this call [weavec-safe:owner-source]
  return o;
}
void m17(struct obj *WEAVEC_OWNED o) {
  if (--o->refs != 0) {
    // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'o' is used after it was given up by '--o->refs' [weavec-safe:owner-moved]
    free(o->name);
    free(o);
  }
// CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: returning while 'o' may still own its block [weavec-safe:owner-leak]
}
void m18(struct obj *WEAVEC_OWNED o) {
  if (--o->refs == 0) {
    free(o->name);
    free(o);
  } else
    // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'o' is used after it was given up by '--o->refs' [weavec-safe:owner-moved]
    puts(o->name);
}
void m19(struct obj *WEAVEC_SHARES o, int c) {
  if (c)
    o->refs++;
// CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: returning with no share of 'o' counted, and it is WEAVEC_SHARES [weavec-safe:owner-count]
}
// (The share goes to the caller with the result.)
struct obj *WEAVEC_OWNED m19a(struct obj *WEAVEC_SHARES o) {
  o->refs++;
  // CHECK-DAG: [[@LINE+2]]:{{[0-9]+}}: error: returning with no share of 'o' counted, and it is WEAVEC_SHARES [weavec-safe:owner-count]
  // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: note: the result is WEAVEC_OWNED, and takes the share that 'o->refs++;' counts: if that is the one for the caller, remove WEAVEC_SHARES
  return o;
}
// CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: WEAVEC_SHARES is for a pointer to a struct that counts its owners [weavec-safe:bad-annotation]
void m20(int *WEAVEC_SHARES o) {
  *o = 1;
}
struct at {
  atomic_int WEAVEC_REFCOUNT refs;
  int v;
};
void m21(struct at *WEAVEC_OWNED a) {
  atomic_fetch_sub(&a->refs, 1);
  // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'a' is used after it may have been given up by 'atomic_fetch_sub(&a->refs, 1)' [weavec-safe:owner-moved]
  if (a->refs == 0)
    free(a);
}
void m22(struct at *WEAVEC_OWNED a) {
  // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'atomic_fetch_sub(&a->refs, 1)' may give up the last share of 'a', and nothing releases the block then [weavec-safe:owner-count]
  if (atomic_fetch_sub(&a->refs, 1) == 0)
    // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'a' is used after it was given up by 'atomic_fetch_sub(&a->refs, 1)' [weavec-safe:owner-moved]
    free(a);
}
void m23(struct obj *WEAVEC_OWNED o) {
  struct obj *mine = obj_ref(o);
  free(o->name);
  free(o);
  obj_unref(mine);
}
void m24(struct holder *h, struct obj *o) {
  h->seen = o;
  o->refs++;
}
void m25(struct obj *WEAVEC_OWNED o) {
  if (o->refs == 1) {
    free(o->name);
    free(o);
    return;
  }
// CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: returning while 'o' may still own its block [weavec-safe:owner-leak]
}
void m26(struct obj *WEAVEC_OWNED o) {
  if (o->refs > 1) {
    free(o->name);
    // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'o' is released by 'free', and it is one share of its block: others may have one [weavec-safe:owner-count]
    free(o);
  } else
    // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'o->refs--' may give up the last share of 'o', and nothing releases the block then [weavec-safe:owner-count]
    o->refs--;
}
