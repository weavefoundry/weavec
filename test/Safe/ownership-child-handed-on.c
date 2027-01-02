// A child that leaves a node after a call that was given it and an array of
// owners, which the callers keep apart from the node (RFC 0043, amendment
// 343).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdbool.h>
#include <stdlib.h>
#include <weavec.h>
enum { MAX = 4, MIN = 2 };
struct entry {
  double box;
  struct node *WEAVEC_OWNED child;
  int id;
};
struct node {
  bool leaf;
  int count;
  struct entry entries[MAX + 1];
};
bool remove_at(struct node *n, int id, struct node * WEAVEC_OWNED * orphans,
               int *norphans) {
  for (int i = 0; i < n->count; i++) {
    if (n->leaf) {
      if (n->entries[i].id != id)
        continue;
      n->entries[i] = n->entries[--n->count];
      n->entries[n->count] = (struct entry){0};
      return true;
    }
    struct node *child = n->entries[i].child;
    if (!remove_at(child, id, orphans, norphans))
      continue;
    if (child->count < MIN) {
      orphans[(*norphans)++] = child;
      n->entries[i] = n->entries[--n->count];
      n->entries[n->count].child = NULL;
    } else
      n->entries[i].box = child->count;
    return true;
  }
  return false;
}
struct pair {
  struct node * WEAVEC_OWNED * WEAVEC_OWNED WEAVEC_COUNTED_BY(n) kids;
  int n;
};
void hand_over(struct pair *p, int i, struct node * WEAVEC_OWNED * to, int *m);
// The array that it is given may be the one that `child` was read from.
bool stepped(struct pair *p, int i, struct node * WEAVEC_OWNED * to, int *m) {
  if (*m)
    to = p->kids;
  struct node *child = p->kids[i];
// expected-error@+1 {{'child' and 'to' overlap, and 'remove_at' may change owners through argument 3 [weavec-safe:call-alias]}}
  if (!remove_at(child, i, to, m))
    return false;
// expected-error@+2 {{'child' points into what '*to' owned before it was replaced [weavec-safe:stale-borrow]}}
// expected-error@+1 {{'child' is given up while 'p->kids[i]' still owns its block [weavec-safe:owner-moved]}}
  to[(*m)++] = child;
  p->kids[i] = NULL;
  return true;
}
bool same(struct pair *p, int i, int *m) {
  struct node *child = p->kids[i];
// expected-error@+1 {{'child' and 'p->kids' overlap, and 'remove_at' may change owners through argument 3 [weavec-safe:call-alias]}}
  if (!remove_at(child, i, p->kids, m))
    return false;
// expected-error@+1 {{'child' is given up while 'p->kids[i]' still owns its block [weavec-safe:owner-moved]}}
  free(child);
  p->kids[i] = NULL;
  return true;
}
void whole(struct pair *p, int i, struct node * WEAVEC_OWNED * to, int *m) {
  struct node *child = p->kids[i];
  hand_over(p, i, to, m);
// expected-error@+2 {{'child' was taken from 'p' before the call to 'hand_over', which may release or replace what 'p' owns [weavec-safe:stale-borrow]}}
// expected-error@+1 {{'child' is given up while 'p->kids[i]' still owns its block [weavec-safe:owner-moved]}}
  to[(*m)++] = child;
  p->kids[i] = NULL;
}
bool apart(struct pair *p, int i, struct node * WEAVEC_OWNED * to, int *m) {
  struct node *child = p->kids[i];
  if (!remove_at(child, i, to, m))
    return false;
  to[(*m)++] = child;
  p->kids[i] = NULL;
  return true;
}
