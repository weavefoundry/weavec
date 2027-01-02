// RFC 0043, amendments 109 to 111: a list walked by one local and released
// through another; a node put in its place in a sorted list, whose first node
// is told by the place it was read from; and a call that changes no global.
//
// RUN: %weavec_cc -fsyntax-only %s
// RUN: not %weavec_cc -fsyntax-only -DBAD %s 2>&1 | FileCheck %s \
// RUN:   --implicit-check-not=error:

#include <stdlib.h>
#include <weavec.h>

WEAVEC_SAFE_FILE

struct node {
  int value;
  struct node *WEAVEC_OWNED next;
};
struct list {
  struct node *WEAVEC_OWNED head;
};
static struct node *WEAVEC_OWNED sorted;
static struct node *WEAVEC_OWNED buckets[16];

static struct node *WEAVEC_OWNED make(int value) {
  struct node *n = calloc(1, sizeof *n);
  if (!n)
    abort();
  n->value = value;
  return n;
}

struct node *WEAVEC_OWNED make_elsewhere(int value);

// The walker goes on before the node is released.
void release(struct node *WEAVEC_OWNED head) {
  struct node *p = head, *n;
  while (p) {
    n = p;
    p = p->next;
    free(n);
  }
}

void clear(struct list *l) {
  struct node *p = l->head;
  while (p != NULL) {
    struct node *n = p;
    p = n->next;
    free(n);
  }
  l->head = NULL;
}

// The first node, by the place it was read from.
void insert(struct list *l, int value) {
  struct node *p, *prev;
  for (prev = p = l->head; p != NULL; p = p->next) {
    if (p->value > value)
      break;
    prev = p;
  }
  struct node *n = make(value);
  n->next = p;
  if (p == l->head)
    l->head = n;
  else
    prev->next = n;
}

void drop(struct list *l, int value) {
  struct node *p, *prev = NULL;
  for (p = l->head; p != NULL; prev = p, p = p->next)
    if (p->value == value)
      break;
  if (p == NULL)
    return;
  if (l->head == p)
    l->head = p->next;
  else
    prev->next = p->next;
  free(p);
}

// What `make` does is seen: it leaves the globals as they are.
void insert_global(int value) {
  struct node *p, *prev = NULL;
  for (p = sorted; p != NULL && p->value <= value; p = p->next)
    prev = p;
  struct node *n = make(value);
  n->next = p;
  if (prev == NULL)
    sorted = n;
  else
    prev->next = n;
}

void insert_bucket(int value, unsigned h) {
  struct node *p, *prev = NULL;
  h %= 16;
  for (p = buckets[h]; p != NULL && p->value <= value; p = p->next)
    prev = p;
  struct node *n = make(value);
  n->next = p;
  if (!prev)
    buckets[h] = n;
  else
    prev->next = n;
}

#ifdef BAD
// CHECK: [[@LINE+8]]:1: error: 'l->head' is left moved when 'not_cleared' returns [weavec-safe:owner-moved]
void not_cleared(struct list *l) {
  struct node *p = l->head;
  while (p) {
    struct node *n = p;
    p = p->next;
    free(n);
  }
}

void used_after(struct node *WEAVEC_OWNED head) {
  struct node *p = head;
  while (p) {
    struct node *n = p;
    p = p->next;
    free(n);
    // CHECK: [[@LINE+1]]:9: error: 'n' is used after it was released by 'free' [weavec-safe:owner-moved]
    if (n->value)
      abort();
  }
}

void some_kept(struct node *WEAVEC_OWNED head, int value) {
  struct node *p = head;
  while (p) {
    struct node *n = p;
    p = p->next;
    if (n->value != value)
      free(n);
    // CHECK: [[@LINE+1]]:3: error: 'n' goes out of scope while it may still own its block, when 'n->value != value' is false [weavec-safe:owner-leak]
  }
}

// `prev` is the first node where the new one goes before it: it is never null.
void before_first(struct list *l, int value) {
  struct node *p, *prev;
  for (prev = p = l->head; p != NULL; p = p->next) {
    if (p->value > value)
      break;
    prev = p;
  }
  struct node *n = make(value);
  // CHECK: [[@LINE+1]]:13: error: 'p' is given up while 'l->head' still owns its block [weavec-safe:owner-moved]
  n->next = p;
  if (prev == NULL)
    l->head = n;
  else
    prev->next = n;
  // CHECK: [[@LINE+1]]:1: error: 'p' goes out of scope while it may still own its block [weavec-safe:owner-leak]
}

// Compared with the first node of another list.
void another(struct list *l, struct list *other, int value) {
  struct node *p, *prev = NULL;
  for (p = l->head; p != NULL && p->value <= value; p = p->next)
    prev = p;
  struct node *n = make(value);
  // CHECK: [[@LINE+1]]:13: error: 'p' is given up while 'l->head' still owns its block [weavec-safe:owner-moved]
  n->next = p;
  if (p == other->head)
    // CHECK: [[@LINE+1]]:8: error: 'l->head' is assigned over while it may still own its block [weavec-safe:owner-leak]
    l->head = n;
  else
    prev->next = n;
  // CHECK: [[@LINE+1]]:1: error: 'p' goes out of scope while it may still own its block [weavec-safe:owner-leak]
}

// Another file may change `sorted`.
void insert_after_call(int value) {
  struct node *p, *prev = NULL;
  // CHECK: [[@LINE+7]]:13: error: 'p' is given up while 'sorted' still owns its block [weavec-safe:owner-moved]
  // CHECK: [[@LINE+1]]:10: note: read here, and the call to 'make_elsewhere' since then may change 'sorted': call it before 'p' is read, so that nothing is called until 'sorted' is assigned
  for (p = sorted; p != NULL && p->value <= value; p = p->next)
    prev = p;
  struct node *n = make_elsewhere(value);
  if (!n)
    return;
  n->next = p;
  if (prev == NULL)
    sorted = n;
  else
    prev->next = n;
}

static void clear_sorted(void) {
  release(sorted);
  sorted = NULL;
}
static struct node *WEAVEC_OWNED make_and_clear(int value) {
  clear_sorted();
  return make(value);
}
void insert_cleared(int value) {
  struct node *p, *prev = NULL;
  for (p = sorted; p != NULL && p->value <= value; p = p->next)
    prev = p;
  struct node *n = make_and_clear(value);
  // CHECK: [[@LINE+1]]:13: error: 'p' is given up while 'sorted' still owns its block [weavec-safe:owner-moved]
  n->next = p;
  if (prev == NULL)
    sorted = n;
  else
    prev->next = n;
}
#endif
