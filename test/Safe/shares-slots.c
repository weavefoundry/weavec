// RFC 0064 §2: the share that a member or an element is, given up where it is:
// the place is assigned next, as after a release.
// RUN: not %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 %s 2>&1 | FileCheck %s --implicit-check-not=error:
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
struct obj {
  int WEAVEC_REFCOUNT refs;
  char *WEAVEC_OWNED name;
};
static void destroy(struct obj *WEAVEC_OWNED o) {
  free(o->name);
  free(o);
}
#define DECREF(o)                                                              \
  do {                                                                         \
    if (--(o)->refs == 0)                                                      \
      destroy(o);                                                              \
  } while (0)
#define XDECREF(o)                                                             \
  do {                                                                         \
    if ((o) && --(o)->refs == 0)                                               \
      destroy(o);                                                              \
  } while (0)
struct vec {
  struct obj * WEAVEC_OWNED * WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) v;
  int n, cap;
};
struct arr {
  struct obj *WEAVEC_OWNED v[8];
  int n;
  struct obj *WEAVEC_OWNED one;
};
void a1(struct arr *a) {
  for (int i = 0; i < a->n && i < 8; i++) {
    DECREF(a->v[i]);
    a->v[i] = NULL;
  }
  a->n = 0;
}
void a2(struct arr *a) {
  DECREF(a->one);
  a->one = NULL;
}
void a3(struct arr *a) {
  if (a->one && --a->one->refs == 0)
    destroy(a->one);
  a->one = NULL;
}
void a4(struct arr *a, struct obj *WEAVEC_OWNED o) {
  XDECREF(a->one);
  a->one = o;
}
void a5(struct vec *WEAVEC_OWNED x) {
  for (int i = 0; i < x->n; i++)
    DECREF(x->v[i]);
  free(x->v);
  free(x);
}
void a6(struct arr *a) {
  if (--a->one->refs == 0) {
    free(a->one->name);
    free(a->one);
  }
  a->one = NULL;
}
void a7(struct arr *WEAVEC_OWNED a) {
  for (int i = 0; i < 8; i++)
    XDECREF(a->v[i]);
  XDECREF(a->one);
  free(a);
}
void b1(struct arr *a) {
  DECREF(a->one);
// CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'a->one' is left moved when 'b1' returns [weavec-safe:owner-moved]
}
void b2(struct arr *a) {
  if (--a->one->refs == 0) {
    destroy(a->one);
    a->one = NULL;
  }
// CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'a->one' is left moved when 'b2' returns [weavec-safe:owner-moved]
}
void b3(struct arr *a) {
  for (int i = 0; i < a->n && i < 8; i++)
    // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'a->v[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]
    DECREF(a->v[i]);
}
void b4(struct arr *a) {
  DECREF(a->one);
  // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'a->one' is used after it was given up by 'DECREF(a->one)' [weavec-safe:owner-moved]
  a->n = a->one->refs;
  a->one = NULL;
}
