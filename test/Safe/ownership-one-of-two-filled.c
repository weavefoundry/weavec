// RFC 0043 amendment 273: a call that is given the address of either of two
// locals fills one of them, and the other has no block.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
struct node {
  int n;
};
struct box {
  struct node *WEAVEC_OWNED a, *WEAVEC_OWNED b;
};
static int make(struct node * WEAVEC_OWNED * out) {
  *out = calloc(1, sizeof **out);
  return *out != NULL;
}
void h1(struct box *p, int k) {
  struct node *a = NULL, *b = NULL;
  make(k ? &a : &b);
  if (a) {
    free(p->a);
    p->a = a;
  } else {
    free(p->b);
    p->b = b;
  }
}
void h2(struct box *p, int k) {
  struct node *a = NULL, *b = NULL;
  make(k ? &a : &b);
// expected-error@+1 {{'b' is replaced by 'make' while it may still own its block [weavec-safe:owner-leak]}}
  make(&b);
  if (a) {
    free(p->a);
    p->a = a;
  } else {
    free(p->b);
    p->b = b;
  }
// expected-error@+1 {{'b' goes out of scope while it may still own its block, when 'a' is not null [weavec-safe:owner-leak]}}
}
void h3(struct box *p, int k) {
  struct node *a = NULL, *b = NULL;
  make(k ? &a : &b);
  make(k ? &b : &a);
  if (a) {
    free(p->a);
    p->a = a;
  } else {
    free(p->b);
    p->b = b;
  }
// expected-error@+1 {{'b' goes out of scope while it may still own its block, when 'a' is not null [weavec-safe:owner-leak]}}
}
void h4(struct box *p, int k) {
  struct node *a = NULL, *b = NULL;
  make(&a);
  if (!a)
    make(&b);
  if (a) {
    free(p->a);
    p->a = a;
  } else {
    free(p->b);
    p->b = b;
  }
}
void h5(struct box *p, int k) {
  struct node *a = NULL, *b = NULL;
  make(&a);
  if (!a)
    make(&b);
// expected-error@+1 {{'b' is replaced by 'make' while it may still own its block [weavec-safe:owner-leak]}}
  make(&b);
  if (a) {
    free(p->a);
    p->a = a;
  } else {
    free(p->b);
    p->b = b;
  }
// expected-error@+1 {{'b' goes out of scope while it may still own its block, when 'a' is not null [weavec-safe:owner-leak]}}
}
