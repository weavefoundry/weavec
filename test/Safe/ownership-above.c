// RFC 0043 amendment 102: a node that a function of the file put below
// another is given to a call that changes it; the one above is still there.
//
// RUN: %weavec_cc -DACCEPT -fsyntax-only %s
// RUN: not %weavec_cc -fsyntax-only %s 2>&1 | FileCheck %s \
// RUN:   --implicit-check-not=error:
#include <stdlib.h>
#include <weavec.h>

WEAVEC_SAFE_FILE

struct node {
  int type;
  struct node *WEAVEC_OWNED kids;
  struct node *last;
  struct node *up;
  struct node *WEAVEC_OWNED next;
};
extern void parse(struct node *n);
extern struct node *WEAVEC_OWNED node_new(void);
extern void append(struct node *to,
                   struct node *WEAVEC_OWNED WEAVEC_ESCAPES n);

static struct node *add(struct node *to WEAVEC_LIFETIMEBOUND) {
  struct node *n = node_new();
  if (!n)
    return NULL;
  append(to, n);
  return n;
}
static struct node *up(struct node *n WEAVEC_LIFETIMEBOUND) { return n->up; }
static struct node *up_too(struct node *n WEAVEC_LIFETIMEBOUND) {
  return up(n);
}

void list(struct node *root) {
  struct node *list = add(root);
  if (!list)
    return;
  for (int i = 0; i < 3; i++) {
    struct node *item = add(list);
    if (item)
      parse(item);
  }
  list->type = 1;
}
void deep(struct node *root) {
  struct node *a = add(root);
  if (!a)
    return;
  struct node *b = add(a);
  if (!b)
    return;
  struct node *c = add(b);
  if (!c)
    return;
  parse(c);
  a->type = 1;
  b->type = 2;
}

#ifndef ACCEPT
void below(struct node *root) {
  struct node *a = add(root);
  struct node *b = a ? add(a) : NULL;
  if (!b)
    return;
  parse(a);
  // CHECK: :[[#@LINE+1]]:3: error: 'b' may point into what 'a' owned before the call to 'parse', which may release or replace it [weavec-safe:stale-borrow]
  b->type = 1;
}
void through_a_reference(struct node *root) {
  struct node *a = add(root);
  struct node *b = a ? up(a) : NULL;
  if (!b)
    return;
  parse(b);
  // CHECK: :[[#@LINE+1]]:3: error: 'a' may point into what 'b' owned before the call to 'parse', {{.*}} [weavec-safe:stale-borrow]
  a->type = 1;
}
void through_two(struct node *root) {
  struct node *a = add(root);
  struct node *b = a ? up_too(a) : NULL;
  if (!b)
    return;
  parse(b);
  // CHECK: :[[#@LINE+1]]:3: error: 'a' may point into what 'b' owned before the call to 'parse', {{.*}} [weavec-safe:stale-borrow]
  a->type = 1;
}
// The local that was above is below it now.
void assigned(struct node *root) {
  struct node *a = add(root);
  if (!a)
    return;
  struct node *b = add(a);
  if (!b)
    return;
  a = b->kids;
  if (!a)
    return;
  parse(b);
  // CHECK: :[[#@LINE+1]]:3: error: 'a' {{.*}} [weavec-safe:stale-borrow]
  a->type = 1;
}
#endif
