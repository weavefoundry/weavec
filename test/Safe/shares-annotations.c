// RFC 0064 §1, §3, §4: where WEAVEC_REFCOUNT, WEAVEC_SHARES and
// WEAVEC_BORROWED may stand.
// RUN: not %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 %s 2>&1 | FileCheck %s --implicit-check-not=error:
#include <stdatomic.h>
#include <stdlib.h>
#include <weavec.h>
struct obj {
  int WEAVEC_REFCOUNT refs;
  char *WEAVEC_OWNED name;
};
struct two {
  int WEAVEC_REFCOUNT a;
  // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: the struct has two counts of its owners: 'a' and 'inside' [weavec-safe:bad-annotation]
  struct obj inside;
};
struct bits {
  // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: WEAVEC_REFCOUNT is on 'refs', which cannot count owners [weavec-safe:bad-annotation]
  unsigned WEAVEC_REFCOUNT refs : 4;
};
struct dbl {
  // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: WEAVEC_REFCOUNT is on 'refs', which cannot count owners [weavec-safe:bad-annotation]
  double WEAVEC_REFCOUNT refs;
};
struct ptr {
  // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: WEAVEC_REFCOUNT is on 'refs', which cannot count owners [weavec-safe:bad-annotation]
  int *WEAVEC_REFCOUNT refs;
};
union un {
  // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: WEAVEC_REFCOUNT is on 'refs', which cannot count owners [weavec-safe:bad-annotation]
  int WEAVEC_REFCOUNT refs;
  long l;
};
struct ok {
  _Atomic unsigned short WEAVEC_REFCOUNT refs;
};
struct val {
  int kind;
  struct obj *WEAVEC_OWNED o;
};
struct plain {
  int x;
};
// CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: WEAVEC_SHARES is for a parameter [weavec-safe:bad-annotation]
struct obj *WEAVEC_SHARES res(struct obj *o);
// CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: WEAVEC_SHARES is for a pointer to a struct that counts its owners [weavec-safe:bad-annotation]
void byval(int WEAVEC_SHARES n);
void lent(struct val WEAVEC_BORROWED v);
// CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: WEAVEC_BORROWED is on a parameter that is passed by value and owns nothing [weavec-safe:bad-annotation]
void lent2(struct plain WEAVEC_BORROWED v);
// CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: WEAVEC_BORROWED is for a field of a struct, the pointers that a parameter points to ('T *WEAVEC_BORROWED *p'), or a parameter that is a struct passed by value [weavec-safe:bad-annotation]
void lent3(struct obj *WEAVEC_BORROWED v);
struct holder {
  // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: WEAVEC_SHARES is for a parameter [weavec-safe:bad-annotation]
  struct obj *WEAVEC_SHARES o;
};
struct opaque;
void counted_elsewhere(struct opaque *WEAVEC_SHARES o);
struct opaque2;
void lent4(struct opaque2 WEAVEC_BORROWED v);
int main(void) {
  return 0;
}
