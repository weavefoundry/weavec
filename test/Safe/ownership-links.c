// RFC 0043 amendments 49 and 50: a node that a function was given starts its
// link with `n->next = l->head;`, which the compiler tests, and is used after
// a function of the file linked it in.
//
// RUN: not %weavec_cc -fsyntax-only %s 2>&1 | FileCheck %s \
// RUN:   --implicit-check-not=error:
#include <stdlib.h>
#include <weavec.h>

WEAVEC_SAFE_FILE

struct node {
  int value;
  char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED name;
  struct node *WEAVEC_OWNED next;
};
struct list {
  struct node *WEAVEC_OWNED head;
  int count;
};
extern struct node *WEAVEC_OWNED other_node(void);
extern void free_all(struct node *WEAVEC_OWNED n);
struct list all;

static struct node *WEAVEC_OWNED node_new(int value) {
  struct node *n = calloc(1, sizeof *n);
  if (n)
    n->value = value;
  return n;
}

// A node on its own has no next one.
static void push(struct list *l, struct node *WEAVEC_OWNED n) {
  if (!n)
    return;
  n->next = l->head;
  l->head = n;
  l->count++;
}
static int push_checked(struct list *l, struct node *WEAVEC_OWNED n) {
  if (!n)
    return 0;
  n->next = l->head;
  l->head = n;
  return 1;
}
static int push_or_free(struct list *l, struct node *WEAVEC_OWNED n) {
  if (!n || l->count > 100) {
    if (n) {
      free(n->name);
      if (n->next)
        abort();
      free(n);
    }
    return -1;
  }
  n->next = l->head;
  l->head = n;
  return 0;
}
static void push_all(struct node *WEAVEC_OWNED n) { push(&all, n); }

static struct node *WEAVEC_OWNED pop(struct list *l) {
  struct node *n = l->head;
  if (n) {
    l->head = n->next;
    n->next = NULL;
  }
  return n;
}
static void clear(struct list *l) {
  struct node *n;
  while ((n = pop(l)) != NULL) {
    free(n->name);
    free(n);
  }
}

void from_another_file(struct list *l) {
  struct node *n = other_node();
  if (!n)
    return;
  n->next = l->head;
  l->head = n;
}

// What else a node owns may well be there.
void set_name(struct node *WEAVEC_OWNED n, struct list *l) {
  n->name = NULL;
  // CHECK: ownership-links.c:[[#@LINE-1]]:6: error: 'n->name' is assigned over while it may still own its block [weavec-safe:owner-leak]
  push(l, n);
}

// Nor does the last node, or one with no child, have one there.
void append(struct node *last, struct node *WEAVEC_OWNED n) { last->next = n; }
void insert_after(struct node *at, struct node *WEAVEC_OWNED n) {
  n->next = at->next;
  at->next = n;
}
// (A link that the function knows of, and the head of a list, are not so.)
void append_known(struct node *last, struct node *WEAVEC_OWNED n) {
  if (last->next)
    last->next = n;
  // CHECK: ownership-links.c:[[#@LINE-1]]:11: error: 'last->next' is assigned over while it may still own its block [weavec-safe:owner-leak]
  else
    free_all(n);
}
void skip(struct node *n) {
  n->next = n->next->next;
  // CHECK: ownership-links.c:[[#@LINE-1]]:6: error: 'n->next' is assigned over while it may still own its block [weavec-safe:owner-leak]
}
void replace(struct list *l, struct node *WEAVEC_OWNED n) {
  l->head = n;
  // CHECK: ownership-links.c:[[#@LINE-1]]:6: error: 'l->head' is assigned over while it may still own its block [weavec-safe:owner-leak]
}

// A link that the function has looked at, or that another gave it with.
void two(struct list *l, struct node *WEAVEC_OWNED a,
         struct node *WEAVEC_OWNED b) {
  a->next = b;
  push(l, a);
  // CHECK: ownership-links.c:[[#@LINE-1]]:11: error: 'a->next' is assigned over by 'push' while it may still own its block [weavec-safe:owner-leak]
}

// After the call, the node is where the function put it.
struct node *add(struct list *l, int value) {
  struct node *n = node_new(value);
  push(l, n);
  return n;
}
void add_used(struct list *l, int value) {
  struct node *n = node_new(value);
  if (!n)
    return;
  push(l, n);
  n->value = 3;
  l->count = n->value;
}
struct node *add_checked(struct list *l, int value) {
  struct node *n = node_new(value);
  if (push_checked(l, n))
    return n;
  return NULL;
}
struct node *add_or_null(struct list *l, int value) {
  struct node *n = node_new(value);
  if (push_or_free(l, n) != 0)
    return NULL;
  n->value++;
  return n;
}
void add_all(int value) {
  struct node *n = node_new(value);
  if (!n)
    return;
  push_all(n);
  n->value = 1;
}

int released(struct list *l, int value) {
  struct node *n = node_new(value);
  if (push_or_free(l, n) != 0)
    return n->value;
  // CHECK: ownership-links.c:[[#@LINE-1]]:12: error: 'n' is used after it was moved to 'push_or_free' [weavec-safe:owner-moved]
  return 0;
}
int untested(struct list *l, int value) {
  struct node *n = node_new(value);
  push_or_free(l, n);
  return n->value;
  // CHECK: ownership-links.c:[[#@LINE-1]]:10: error: 'n' is used after it was moved to 'push_or_free' [weavec-safe:owner-moved]
}
int cleared(struct list *l, int value) {
  struct node *n = node_new(value);
  if (!n)
    return 0;
  push(l, n);
  clear(l);
  return n->value;
  // CHECK: ownership-links.c:[[#@LINE-1]]:10: error: 'n' was taken from 'l' before the call to 'clear', which may release or replace what 'l' owns [weavec-safe:stale-borrow]
}
int assigned(struct list *l, int value) {
  struct node *n = node_new(value);
  if (!n)
    return 0;
  push(l, n);
  free(pop(l));
  return n->value;
  // CHECK: ownership-links.c:[[#@LINE-1]]:10: error: 'n' was taken from 'l' before the call to 'pop', which may release or replace what 'l' owns [weavec-safe:stale-borrow]
}
int cleared_global(int value) {
  struct node *n = node_new(value);
  if (!n)
    return 0;
  push_all(n);
  clear(&all);
  return n->value;
  // CHECK: ownership-links.c:[[#@LINE-1]]:10: error: 'n' was taken from 'all' before the call to 'clear', which may release or replace what 'all' owns [weavec-safe:stale-borrow]
}
void twice(struct list *l, int value) {
  struct node *n = node_new(value);
  push(l, n);
  push(l, n);
  // CHECK: ownership-links.c:[[#@LINE-1]]:11: error: 'n' is given up again after it was moved to 'push' [weavec-safe:owner-moved]
}
