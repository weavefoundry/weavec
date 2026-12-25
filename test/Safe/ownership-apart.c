// RFC 0043 amendment 22: a change of an owner that the function does not name
// ends the borrows that may point below it, and no others: not one into
// another field of the same struct, or below another field.
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct node { int v; struct node *WEAVEC_OWNED next; };
struct two { struct node *WEAVEC_OWNED a, *WEAVEC_OWNED b; };
struct node *WEAVEC_OWNED node_new(int v);
void node_free(struct node *WEAVEC_OWNED n);

// Two lists in one struct, each with its tail.
struct two *WEAVEC_OWNED read_two(FILE *f) {
  struct two *t = calloc(1, sizeof *t);
  if (t == NULL)
    return NULL;
  t->a = node_new(0);
  t->b = node_new(0);
  struct node *aend = t->a, *bend = t->b;
  for (int c; aend && bend && (c = getc(f)) != EOF;) {
    if (c & 1) {
      node_free(aend->next);
      aend->next = node_new(c);
      aend = aend->next;
    } else {
      node_free(bend->next);
      bend->next = node_new(c);
      bend = bend->next;
    }
  }
  return t;
}
// Two cursors in one list.
int one_list(struct two *t) {
  struct node *slow = t->a, *fast = t->a;
  while (fast && fast->next) {
    fast = fast->next;
    slow = slow->next;
  }
  if (!slow)
    return 0;
  node_free(slow->next);
  slow->next = NULL;
  return fast ? fast->v : 0; // expected-error {{'fast' points into what 'slow->next' owned before it was moved to 'node_free' [weavec-safe:stale-borrow]}}
}
// One that may be in either list.
int either(struct two *t, int k) {
  struct node *some = k ? t->a : t->b, *b = t->b;
  if (!some || !b)
    return 0;
  b = b->next;
  node_free(some->next);
  some->next = NULL;
  return b ? b->v : 0; // expected-error {{'b' points into what 'some->next' owned before it was moved to 'node_free' [weavec-safe:stale-borrow]}}
}
// One that is the struct itself, on one path.
struct tree { int v; struct tree *WEAVEC_OWNED left, *WEAVEC_OWNED right; };
void tree_free(struct tree *WEAVEC_OWNED t);
int maybe_itself(struct tree *t, int k) {
  struct tree *at = k ? t : t->left, *right = t->right;
  if (!at)
    return 0;
  tree_free(at->right);
  at->right = NULL;
  return right ? right->v : 0; // expected-error {{'right' points into what 'at->right' owned before it was moved to 'tree_free' [weavec-safe:stale-borrow]}}
}
int other_side(struct tree *t) {
  struct tree *left = t->left, *right = t->right;
  if (!left || !right)
    return 0;
  tree_free(left->right);
  left->right = NULL;
  return right->v + left->v;
}

// Another field of the element a cursor is at.
struct entry {
  char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED name;
  struct entry *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_NULL_TERMINATED child;
};
void free_dir(struct entry *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_NULL_TERMINATED dir);
void show(struct entry *WEAVEC_OWNED *WEAVEC_NULL_TERMINATED dir) {
  for (; *dir != NULL; dir++) {
    char *name = (*dir)->name;
    struct entry *WEAVEC_OWNED *WEAVEC_OWNED sub = (*dir)->child;
    (*dir)->child = NULL;
    puts(name);
    free_dir(sub);
    puts(name);
  }
}
void show_replaced(struct entry *WEAVEC_OWNED *WEAVEC_NULL_TERMINATED dir) {
  for (; *dir != NULL; dir++) {
    char *name = (*dir)->name;
    free((*dir)->name);
    (*dir)->name = NULL;
    puts(name); // expected-error {{'name' points into what '(*dir)->name' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  }
}
// The cursor is at another element: the name may be below its child.
void moved_on(struct entry *WEAVEC_OWNED *WEAVEC_NULL_TERMINATED dir) {
  if (*dir == NULL)
    return;
  char *name = (*dir)->name;
  dir++;
  if (*dir == NULL)
    return;
  struct entry *WEAVEC_OWNED *WEAVEC_OWNED sub = (*dir)->child;
  (*dir)->child = NULL;
  free_dir(sub);
  puts(name); // expected-error {{'name' points into what '(*dir)->child' owned before it was moved into 'sub' [weavec-safe:stale-borrow]}}
}
