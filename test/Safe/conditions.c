// RFC 0041 amendment 49: each condition in one form, whichever macro wrote it.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
#define likely(x) __builtin_expect(!!(x), 1)
#define unlikely(x) __builtin_expect(!!(x), 0)
[[noreturn]] void die(const char *what);
// macOS's `assert`, and others'.
#define ASSERT(e) (__builtin_expect(!(e), 0) ? die(#e) : (void)0)
#define REQUIRE(e) ((void)((e) || (die(#e), 0)))
#define VERIFY(e)                                                              \
  do {                                                                         \
    if (unlikely(!(e)))                                                        \
      die(#e);                                                                 \
  } while (0)
struct node {
  struct node *WEAVEC_OWNED next;
  int key;
};
struct list {
  struct node *WEAVEC_OWNED first;
  struct node *last;
  int count;
};
void asserted(struct list *l, struct node *WEAVEC_OWNED n) {
  ASSERT(!l->first);
  l->first = n;
}
void asserted_why(struct list *l, struct node *WEAVEC_OWNED n) {
  ASSERT(l->first == NULL && "empty");
  l->first = n;
}
void required(struct list *l, struct node *WEAVEC_OWNED n) {
  REQUIRE(l->count == 0 && !l->first);
  l->first = n;
}
void verified(struct list *l, struct node *WEAVEC_OWNED n) {
  VERIFY(l->count == 0 && !l->first);
  l->first = n;
}
void either(struct list *l, struct node *WEAVEC_OWNED n) {
  ASSERT(l->count == 0 || !l->first);
// expected-error@+1 {{'l->first' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  l->first = n;
}
void wrong(struct list *l, struct node *WEAVEC_OWNED n) {
  ASSERT(l->first);
// expected-error@+1 {{'l->first' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  l->first = n;
}
void hinted(struct list *l, struct node *WEAVEC_OWNED n) {
  if (likely(l->first == NULL))
    l->first = n;
  else
    free(n);
}
void not_both(struct list *l, struct node *WEAVEC_OWNED n) {
  if (!(l->first == NULL && l->count == 0))
    die("x");
  l->first = n;
}
void not_either(struct list *l, struct node *WEAVEC_OWNED n) {
  if (!(l->first == NULL || l->count == 0))
    die("x");
// expected-error@+1 {{'l->first' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  l->first = n;
}
void as_number(struct list *l, struct node *WEAVEC_OWNED n) {
  if ((l->first != NULL) != 0)
    die("x");
  l->first = n;
}
void twice(struct list *l, struct node *WEAVEC_OWNED n) {
  if (!!l->first || !!(l->count > 0))
    die("x");
  l->first = n;
}
void release(struct node *WEAVEC_OWNED n) {
  while (unlikely(!!n)) {
    struct node *WEAVEC_OWNED next = n->next;
    free(n);
    n = next;
  }
}
