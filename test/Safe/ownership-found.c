// RFC 0043 amendment 32: a local with no annotation that starts as a borrow
// and is given a block later owns it from there on (find or create).
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify %s
// RUN: %weavec_cc -O2 -fweavec-safe -DRUN %s -o %t && %t
// expected-note@* 0+ {{}}
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct node {
  struct node *WEAVEC_OWNED next;
  char *WEAVEC_OWNED key;
  int count;
};
struct table {
  struct node *WEAVEC_OWNED head;
  int nodes;
};

static struct node *find(struct table *t WEAVEC_LIFETIMEBOUND,
                         const char *key) {
  for (struct node *n = t->head; n; n = n->next)
    if (strcmp(n->key, key) == 0)
      return n;
  return NULL;
}

int bump(struct table *t, const char *key) {
  struct node *n = find(t, key);
  if (!n) {
    n = calloc(1, sizeof *n);
    if (!n)
      return -1;
    n->key = strdup(key);
    if (!n->key) {
      free(n);
      return -1;
    }
    n->next = t->head;
    t->head = n;
    t->nodes++;
  }
  return ++n->count;
}

// The search in place.
int bump_here(struct table *t, const char *key) {
  struct node *n = t->head;
  while (n && strcmp(n->key, key) != 0)
    n = n->next;
  if (n)
    return ++n->count;
  n = calloc(1, sizeof *n);
  if (!n)
    return -1;
  n->count = 1;
  n->key = strdup(key);
  n->next = t->head;
  t->head = n;
  t->nodes++;
  return 1;
}

#ifndef RUN
void node_free(struct node *WEAVEC_OWNED n);
void drop(struct table *t);

// What was found is the table's.
void found_freed(struct table *t, const char *key) {
  struct node *n = find(t, key);
  if (n) {
    node_free(n); // expected-error {{'n' is given up and only borrows 'find(t, key)' [weavec-safe:owner-source]}}
    return;
  }
  n = calloc(1, sizeof *n);
  free(n);
}

void leaked(struct table *t, const char *key) {
  struct node *n = find(t, key);
  if (!n)
    n = calloc(1, sizeof *n); // expected-error@+1 {{may still own its block [weavec-safe:owner-leak]}}
}

void ended(struct table *t, const char *key) {
  struct node *n = find(t, key);
  drop(t);
  if (n) // expected-error {{weavec-safe:stale-borrow}}
    n->count = 0;
  n = calloc(1, sizeof *n);
  free(n);
}

// Released on a path where it may be either.
void either(struct table *t, const char *key) {
  struct node *n = find(t, key);
  if (!n)
    n = calloc(1, sizeof *n);
  free(n); // expected-error {{weavec-safe:owner-moved}}
}

// A block given over a block.
void over(struct table *t, const char *key) {
  struct node *n = find(t, key);
  if (!n)
    n = calloc(1, sizeof *n);
  n = find(t, key); // expected-error {{'n' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
}
#endif

int main(void) {
  struct table t = {0};
  int ok = bump(&t, "a") == 1 && bump(&t, "b") == 1 && bump(&t, "a") == 2 &&
           bump_here(&t, "b") == 2 && bump_here(&t, "c") == 1 && t.nodes == 3;
  while (t.head) {
    struct node *WEAVEC_OWNED n = t.head;
    t.head = n->next;
    n->next = NULL;
    free(n->key);
    free(n);
  }
  return ok ? 0 : 2;
}
