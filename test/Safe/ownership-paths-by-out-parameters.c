// RFC 0043 amendment 273: a test of a local that a call filled, 'open(&ok)',
// tells paths apart until another call is given its address.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
struct node {
  int n;
};
struct box {
  struct node *WEAVEC_OWNED a, *WEAVEC_OWNED b;
  int ready;
};
static int make(struct node * WEAVEC_OWNED * out) {
  *out = calloc(1, sizeof **out);
  return *out != NULL;
}
int look(int *ok);
int test(void);
void g1(struct box *p) {
  int ok = 0;
  struct node *n = NULL;
  make(&n);
  look(&ok);
  if (ok) {
    free(p->a);
    p->a = n;
  }
  look(&ok);
  if (!ok)
// expected-error@+1 {{'n' is used after it may have been moved into 'p->a' [weavec-safe:owner-moved]}}
    free(n);
// expected-error@+1 {{'n' goes out of scope while it may still own its block, when 'ok' is 0 [weavec-safe:owner-leak]}}
}
void g2(struct box *p) {
  int ok = 0;
  struct node *n = NULL;
  make(&n);
  look(&ok);
  if (ok) {
    free(p->a);
    p->a = n;
  }
  if (!ok)
    free(n);
}
void g3(struct box *p) {
  int ok = 0;
  struct node *n = NULL;
  make(&n);
  look(&ok);
  if (ok) {
    free(p->a);
    p->a = n;
  }
  test();
  if (!ok)
    free(n);
}
void g4(struct box *p) {
  int ok = 0;
  int *q = &ok;
  struct node *n = NULL;
  make(&n);
  look(&ok);
  if (ok) {
    free(p->a);
    p->a = n;
  }
  *q = 0;
  if (!ok)
// expected-error@+1 {{'n' is used after it may have been moved into 'p->a' [weavec-safe:owner-moved]}}
    free(n);
// expected-error@+1 {{'n' goes out of scope while it may still own its block, when 'ok' is 0 [weavec-safe:owner-leak]}}
}
void g5(struct box *p) {
  struct {
    int ok;
  } s = {0};
  struct node *n = NULL;
  make(&n);
  look(&s.ok);
  if (s.ok) {
    free(p->a);
    p->a = n;
  }
  look(&s.ok);
  if (!s.ok)
// expected-error@+1 {{'n' is used after it may have been moved into 'p->a' [weavec-safe:owner-moved]}}
    free(n);
// expected-error@+1 {{'n' goes out of scope while it may still own its block, when 's.ok' is 0 [weavec-safe:owner-leak]}}
}
void g6(struct box *p, int k) {
  int a = 0, b = 0;
  struct node *n = NULL;
  make(&n);
  look(&a);
  if (a) {
    free(p->a);
    p->a = n;
  }
  look(k ? &a : &b);
  if (!a)
// expected-error@+1 {{'n' is used after it may have been moved into 'p->a' [weavec-safe:owner-moved]}}
    free(n);
// expected-error@+1 {{'n' goes out of scope while it may still own its block, when 'a' is 0 [weavec-safe:owner-leak]}}
}
void g7(struct box *p) {
  int a[2] = {0};
  struct node *n = NULL;
  make(&n);
  look(&a[0]);
  if (a[0]) {
    free(p->a);
    p->a = n;
  }
  look(a);
  if (!a[0])
// expected-error@+1 {{'n' is used after it may have been moved into 'p->a' [weavec-safe:owner-moved]}}
    free(n);
// expected-error@+1 {{'n' goes out of scope while it may still own its block, when 'a[0]' is 0 [weavec-safe:owner-leak]}}
}
void g8(struct box *p) {
  int ok = 0;
  struct node *n = NULL;
  make(&n);
  look(&ok);
  if (ok) {
    free(p->a);
    p->a = n;
  }
  if (test() || look(&ok))
    test();
  if (!ok)
// expected-error@+1 {{'n' is used after it may have been moved into 'p->a' [weavec-safe:owner-moved]}}
    free(n);
// expected-error@+1 {{'n' goes out of scope while it may still own its block, when 'ok' is 0 [weavec-safe:owner-leak]}}
}
void g9(struct box *p) {
  struct node *m = NULL, *n = NULL;
  make(&n);
  make(&m);
  if (m) {
    free(p->a);
    p->a = n;
  }
// expected-error@+1 {{'m' is replaced by 'make' while it may still own its block [weavec-safe:owner-leak]}}
  make(&m);
  if (!m)
// expected-error@+1 {{'n' is used after it may have been moved into 'p->a' [weavec-safe:owner-moved]}}
    free(n);
  free(m);
// expected-error@+1 {{'n' goes out of scope while it may still own its block, when 'm' is null [weavec-safe:owner-leak]}}
}
