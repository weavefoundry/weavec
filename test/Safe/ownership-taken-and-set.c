// RFC 0043 amendment 282: a call that takes the block of a place and is given
// the place's address too: `split(b, 1, &b, &c);`. Where it only stores
// there, the place is empty before it runs.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdbool.h>
#include <stdlib.h>
#include <weavec.h>
typedef struct Node {
  struct Node *WEAVEC_OWNED next;
  int v;
} Node;
typedef struct {
  Node *WEAVEC_OWNED head;
} List;
Node *WEAVEC_OWNED pop(List *l);
static Node *WEAVEC_OWNED take(List *l) {
  Node *n = l->head;
  if (n) {
    l->head = n->next;
    n->next = NULL;
  }
  return n;
}
static void split(Node *WEAVEC_OWNED n, Node * WEAVEC_OWNED * a,
                  Node * WEAVEC_OWNED * b) {
  if (!n) {
    *a = NULL;
    *b = NULL;
    return;
  }
  *b = n->next;
  n->next = NULL;
  *a = n;
}
static void freeall(Node *WEAVEC_OWNED n) {
  while (n) {
    Node *t = n->next;
    free(n);
    n = t;
  }
}
static int look(Node *WEAVEC_OWNED n) {
  int v = n ? n->v : 0;
  freeall(n);
  return v;
}
static int two(int a, const Node *b) { return a + (b ? b->v : 0); }
static bool maybe(Node *WEAVEC_OWNED n, Node * WEAVEC_OWNED * out) {
  if (!n)
    return false;
  *out = n;
  return true;
}
static void reads(Node *WEAVEC_OWNED n, Node * WEAVEC_OWNED * out) {
  Node *old = *out;
  *out = n;
  freeall(old);
}
// expected-error@+2 {{'b' is used in the expression in which 'look' may release it [weavec-safe:stale-borrow]}}
// expected-error@+1 {{'b' is used after it was moved to 'look' [weavec-safe:owner-moved]}}
static int f1(Node *WEAVEC_OWNED b) { return two(look(b), b); }
static void f2(Node *WEAVEC_OWNED b) {
  Node *c;
  split(b, &b, &c);
  freeall(c);
  freeall(b);
}
static void f3(Node *WEAVEC_OWNED b) {
  Node *c;
  split(b, &c, &b);
  freeall(c);
  freeall(b);
}
static void f4(Node *WEAVEC_OWNED b) {
  Node *c;
  Node *p = b;
  split(b, &b, &c);
  if (p)
// expected-error@+1 {{'p' points into what 'b' owned before it was moved to 'split' [weavec-safe:stale-borrow]}}
    p->v = 1;
  freeall(c);
  freeall(b);
} // p
static void f5(Node *WEAVEC_OWNED b) {
// expected-error@+2 {{'b' is moved to 'reads' (argument 1) and passed to it again (argument 2) [weavec-safe:owner-moved]}}
// expected-error@+1 {{'b' is used after it was moved to 'reads' [weavec-safe:owner-moved]}}
  reads(b, &b);
  freeall(b);
}
static void f6(Node *WEAVEC_OWNED b) {
// expected-error@+3 {{'&b' and '&b' overlap, and 'split' may change owners through argument 2 [weavec-safe:call-alias]}}
// expected-error@+2 {{'b' is used after it was moved to 'split' [weavec-safe:owner-moved]}}
// expected-error@+1 {{'b' is replaced by 'split' while it may still own its block [weavec-safe:owner-leak]}}
  split(b, &b, &b);
  freeall(b);
}
static void f7(Node *WEAVEC_OWNED b) {
  if (b)
// expected-error@+3 {{'&b->next' and '&b' overlap, and 'split' may change owners through argument 2 [weavec-safe:call-alias]}}
// expected-error@+2 {{'b' is moved to 'split' (argument 1) and passed to it again (argument 3) [weavec-safe:owner-moved]}}
// expected-error@+1 {{'b->next' is replaced by 'split' while it may still own its block [weavec-safe:owner-leak]}}
    split(b, &b, &b->next);
  freeall(b);
}
static void f8(Node *WEAVEC_OWNED b) {
  Node *c;
  split(b, &b, &c);
  freeall(c);
// expected-error@+1 {{returning while 'b' may still own its block [weavec-safe:owner-leak]}}
}
static void f9(Node *WEAVEC_OWNED b) {
  Node *c;
  split(b, &c, &b);
  freeall(c);
  split(b, &c, &b);
  freeall(c);
  freeall(b);
}
static void g1(List *l) {
  Node *c;
  split(l->head, &l->head, &c);
  freeall(c);
}
static void g2(List *l) {
  Node *c;
  split(l->head, &c, &l->head);
  freeall(c);
}
static void g3(List *l) {
  Node *c;
  const Node *p = l->head;
  split(l->head, &c, &l->head);
  freeall(c);
  if (p)
// expected-error@+1 {{'p' points into what 'c' owned before it was moved to 'freeall' [weavec-safe:stale-borrow]}}
    (void)p->v;
}
static void g4(List *l, Node *WEAVEC_OWNED n) {
  if (!maybe(n, &n))
    return;
  freeall(n);
}
void ext(Node *WEAVEC_OWNED n, Node * WEAVEC_OWNED * a,
         Node * WEAVEC_OWNED * b);
void ext2(Node * WEAVEC_OWNED * a, Node * WEAVEC_OWNED * b,
          Node *WEAVEC_OWNED n);
static void g5(Node *WEAVEC_OWNED b) {
  Node *c = NULL;
  ext(b, &b, &c);
  freeall(c);
  freeall(b);
}
static void g6(Node *WEAVEC_OWNED b) {
  Node *c = NULL;
// expected-error@+1 {{'b' is moved to 'ext2' (argument 3) and passed to it again (argument 1) [weavec-safe:owner-moved]}}
  ext2(&b, &c, b);
  freeall(c);
// expected-error@+1 {{'b' is used after it was moved to 'ext2' [weavec-safe:owner-moved]}}
  freeall(b);
}
int main(void) {
  f1(NULL);
  f2(NULL);
  f3(NULL);
  f4(NULL);
  f5(NULL);
  f6(NULL);
  f7(NULL);
  f8(NULL);
  f9(NULL);
  List l = {0};
  g1(&l);
  g2(&l);
  g3(&l);
  g4(&l, NULL);
  g5(NULL);
  g6(NULL);
  freeall(take(&l));
// expected-error@+1 {{'l.head' goes out of scope while it may still own its block [weavec-safe:owner-leak]}}
}
