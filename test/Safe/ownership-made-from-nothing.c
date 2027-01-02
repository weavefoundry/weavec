// RFC 0043 amendment 328: what a function returns holds what it was given,
// and is null where that is.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
typedef struct expr {
  int op;
  char *WEAVEC_OWNED text;
  struct expr *WEAVEC_OWNED left, *WEAVEC_OWNED right;
} expr;
static expr *WEAVEC_OWNED make(int op, expr *WEAVEC_OWNED left,
                               expr *WEAVEC_OWNED right) {
  expr *e = calloc(1, sizeof *e);
  if (!e)
    exit(1);
  e->op = op;
  e->left = left;
  e->right = right;
  return e;
}
static expr *WEAVEC_OWNED leaf(int op) {
  expr *e = calloc(1, sizeof *e);
  if (!e)
    exit(1);
  e->op = op;
  return e;
}
static expr *WEAVEC_OWNED leaf2(int op) {
  expr *e = malloc(sizeof *e);
  if (!e)
    return NULL;
  e->op = op;
  e->left = e->right = NULL;
  e->text = NULL;
  return e;
}
static expr *WEAVEC_OWNED leaf3(int op) { return make(op, NULL, NULL); }
static void drop(expr *WEAVEC_OWNED e) {
  if (!e)
    return;
  drop(e->left);
  drop(e->right);
  free(e->text);
  free(e);
}
void use_t1(int a) {
  expr *e = leaf(a);
  free(e);
}
void use_t2(int a) {
  expr *e = leaf2(a);
  free(e);
}
void use_t3(int a) {
  expr *e = make(a, NULL, NULL);
  free(e);
}
void use_t4(int a) {
  expr *e = make(a, leaf(1), NULL);
// expected-error@+1 {{'e->left' may still own its block when 'e' is released [weavec-safe:owner-leak]}}
  free(e);
}
void use_t5(int a) {
  expr *e = leaf3(a);
  free(e);
}
void use_t6(int a) {
  expr *e = make(a, NULL, leaf(3));
  drop(e->right);
  free(e);
}
void use_t7(int a) {
  expr *e = make(a, NULL, NULL);
  e->left = leaf(3);
// expected-error@+1 {{'e->left' may still own its block when 'e' is released [weavec-safe:owner-leak]}}
  free(e);
}
void use_t8(int a) {
  expr *e = make(a, NULL, NULL);
  if (a)
    e->left = leaf(3);
  if (!a)
    free(e);
  else {
    drop(e->left);
    free(e);
  }
}
/* Other forms of the function, and what it must not be taken for. */
static void hang(expr *e) {
  if (!e->left)
    e->left = leaf(9);
}
static expr *WEAVEC_OWNED made_and_hung(int op, expr *WEAVEC_OWNED left) {
  expr *e = leaf(op);
  e->left = left;
  hang(e);
  return e;
}
void use_u1(int a) {
  expr *e = made_and_hung(a, NULL);
// expected-error@+1 {{'e->left' may still own its block when 'e' is released [weavec-safe:owner-leak]}}
  free(e);
}
static expr *WEAVEC_OWNED made_or_leaf(int op, expr *WEAVEC_OWNED left) {
  expr *e = leaf(op);
  if (left)
    e->left = left;
  else
    e->left = leaf(3);
  return e;
}
void use_u2(int a) {
  expr *e = made_or_leaf(a, NULL);
// expected-error@+1 {{'e->left' may still own its block when 'e' is released [weavec-safe:owner-leak]}}
  free(e);
}
static expr *WEAVEC_OWNED one_side(int op, expr *WEAVEC_OWNED left) {
  expr *e = leaf(op);
  if (op > 3)
    e->left = left;
  else
    e->right = left;
  return e;
}
void use_u3(int a) {
  expr *e = one_side(a, NULL);
  free(e);
}
static expr *WEAVEC_OWNED from_a_literal(int op, expr *WEAVEC_OWNED left,
                                         const char *text) {
  expr *e = malloc(sizeof *e);
  if (!e)
// expected-error@+1 {{returning while 'left' may still own its block [weavec-safe:owner-leak]}}
    return NULL;
  *e = (expr){.op = op, .left = left};
  (void)text;
  return e;
}
void use_u4(int a) {
  expr *e = from_a_literal(a, NULL, NULL);
  free(e);
}
static expr *last;
static void touch(void) {
  if (last)
    hang(last);
}
static expr *WEAVEC_OWNED seen_by_others(int op, expr *WEAVEC_OWNED left) {
  expr *e = leaf(op);
  e->left = left;
  last = e;
  touch();
  return e;
}
void use_u5(int a) {
  expr *e = seen_by_others(a, NULL);
// expected-error@+1 {{'e->left' may still own its block when 'e' is released [weavec-safe:owner-leak]}}
  free(e);
}
static expr *WEAVEC_OWNED none_or_leaf(expr *WEAVEC_OWNED left) {
  if (!left)
    return leaf(2);
  return make(3, NULL, left);
}
void use_u7(void) {
  expr *e = none_or_leaf(NULL);
  free(e);
}
static expr *WEAVEC_OWNED passed_on(int op, expr *WEAVEC_OWNED left) {
  if (op == 4)
    return make(3, leaf(1), left);
  return make(3, NULL, left);
}
void use_u8(void) {
  expr *e = passed_on(4, NULL);
  drop(e->left);
  free(e);
}
void use_u9(void) {
  expr *e = passed_on(4, NULL);
// expected-error@+1 {{'e->left' may still own its block when 'e' is released [weavec-safe:owner-leak]}}
  free(e);
}
void use_u10(void) {
  expr *e = passed_on(4, leaf(1));
  drop(e->left);
// expected-error@+1 {{'e->right' may still own its block when 'e' is released [weavec-safe:owner-leak]}}
  free(e);
}
/* `add(NULL, name)` gives a block, and `add(dir, name)` keeps one. */
typedef struct dir {
  struct dir *WEAVEC_OWNED sub;
  int n;
} dir;
static dir *WEAVEC_OWNED add(dir *up, int n) {
  dir *d = calloc(1, sizeof *d);
  if (!d)
    exit(1);
  d->n = n;
  if (up && !up->sub)
    up->sub = d;
// expected-error@+1 {{'d' is used after it may have been moved into 'up->sub' [weavec-safe:owner-moved]}}
  return d;
}
int depth(void) {
  dir *top = add(NULL, 1);
  int n = top->n;
  if (top->sub)
    abort();
  free(top);
  return n;
}
