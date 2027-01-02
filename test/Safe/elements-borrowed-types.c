// RFC 0072: the types of pointers to functions, functions that call each other,
// and where WEAVEC_BORROWED may stand.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
struct node {
  struct node *next;
  int value;
};
typedef void anyfn(struct node **a);
typedef void lentfn(struct node *WEAVEC_BORROWED *a);
struct node *kept;
static void keeps(struct node **a) { kept = *a; }
static void reads(struct node **a) { (*a)->value++; }
// A pointer to a function that says it keeps none is given none that does.
anyfn *const any_keeps = keeps, *const any_reads = reads;
lentfn *const lent_reads = reads;
// expected-error@+1 {{'keeps' does not say that it only borrows the pointers that parameter 1 points to, and the type of the function pointer it is given to says otherwise [weavec-safe:escape]}}
lentfn *const lent_keeps = keeps;
// expected-error@+1 {{'n' is borrowed for this call and the function may keep it: the pointers that parameter 1 points to are not WEAVEC_BORROWED [weavec-safe:escape]}}
void by_any(struct node *n, anyfn *f) { f(&n); }
void by_lent(struct node *n, lentfn *f) { f(&n); }

// Functions that call each other keep what one of them does.
static void odd(struct node **a, int n);
static void even(struct node **a, int n) {
  if (n > 0)
    odd(a, n - 1);
}
static void odd(struct node **a, int n) {
  if (n > 0)
    even(a, n - 1);
  else
    kept = *a;
}
static void left(struct node **a, int n);
static void right(struct node **a, int n) {
  if (n > 0)
    left(a, n - 1);
}
static void left(struct node **a, int n) {
  if (n > 0)
    right(a, n - 1);
  else
    *a = (*a)->next;
}
void both(struct node *n) {
  left(&n, 2);
// expected-error@+1 {{'n' is borrowed for this call and 'odd' keeps it, or gives it to a function that may: the pointers that parameter 'a' points to are not WEAVEC_BORROWED [weavec-safe:escape]}}
  odd(&n, 2);
}

// Where the annotation may stand, and what WEAVEC_KEPT_BY may name.
// expected-error@+1 {{WEAVEC_BORROWED is for a field of a struct, the pointers that a parameter points to ('T *WEAVEC_BORROWED *p'), or a parameter that is a struct passed by value [weavec-safe:bad-annotation]}}
void on_itself(struct node *WEAVEC_BORROWED a);
// expected-error@+1 {{WEAVEC_KEPT_BY on 'n' names 'a', which is no pointer to a struct, or to pointers, that the function may change [weavec-safe:bad-annotation]}}
void no_elements(int *a, struct node *WEAVEC_KEPT_BY(a) n);
void elements(struct node *WEAVEC_BORROWED *a, struct node *WEAVEC_KEPT_BY(a) n);
struct side {
  const int *WEAVEC_BORROWED at[2];
};
int sides(const int *a, const int *b) {
  struct side s = {{a, b}};
  s.at[0] = s.at[1];
  return *s.at[0];
}
struct plain {
  const int *at[2];
};
int plains(const int *a, const int *b) {
// expected-error@+2 {{'a' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
// expected-error@+1 {{'b' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
  struct plain s = {{a, b}};
  return *s.at[0];
}
// expected-error@+1 {{WEAVEC_KEPT_BY on 'n' names 'a', and the pointers it points to are not WEAVEC_BORROWED [weavec-safe:bad-annotation]}}
void plain_elements(struct node **a, struct node *WEAVEC_KEPT_BY(a) n);
