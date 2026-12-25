// RFC 0043 amendment 31: an owner local that takes the block of a slot whose
// place is assigned later borrows it until then: a list walked by the address
// of its links gives up one node.
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify %s
// RUN: %weavec_cc -O2 -fweavec-safe -DRUN %s -o %t && %t
// expected-note@* 0+ {{}}
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct node {
  struct node *WEAVEC_OWNED next;
  char *WEAVEC_OWNED key;
};
struct table {
  struct node *WEAVEC_OWNED head[4];
  int count;
};

static void node_free(struct node *WEAVEC_OWNED n) {
  if (n->next)
    abort();
  free(n->key);
  free(n);
}

int del(struct table *t, const char *key) {
  for (struct node *WEAVEC_OWNED *p = &t->head[key[0] & 3]; *p;
       p = &(*p)->next) {
    struct node *WEAVEC_OWNED n = *p;
    if (strcmp(n->key, key) == 0) {
      *p = n->next;
      n->next = NULL;
      node_free(n);
      t->count--;
      return 1;
    }
  }
  return 0;
}

// The same, in a loop that removes more than one.
int prune(struct table *t, char first) {
  int gone = 0;
  struct node *WEAVEC_OWNED *p = &t->head[first & 3];
  while (*p) {
    struct node *WEAVEC_OWNED n = *p;
    if (n->key[0] == first) {
      *p = n->next;
      n->next = NULL;
      node_free(n);
      gone++;
    } else {
      p = &n->next;
    }
  }
  return gone;
}

int take(struct table *t, int at) {
  struct node *WEAVEC_OWNED *p = &t->head[at & 3];
  struct node *WEAVEC_OWNED n = *p;
  int length = n && n->key ? (int)strlen(n->key) : 0;
  *p = NULL;
  if (n)
    node_free(n);
  return length;
}

#ifndef RUN
void early(struct table *t, int c) {
  struct node *WEAVEC_OWNED *p = &t->head[0];
  struct node *WEAVEC_OWNED n = *p;
  if (c) {
    node_free(n); // expected-error {{'n' is given up while '*p' still owns its block [weavec-safe:owner-moved]}}
    return;
  }
  *p = NULL;
  node_free(n);
}

void leaked(struct table *t) {
  struct node *WEAVEC_OWNED *p = &t->head[0];
  struct node *WEAVEC_OWNED n = *p;
  if (n)
    *p = NULL;
} // expected-error {{'n' goes out of scope while it may still own its block [weavec-safe:owner-leak]}}

// The place is another one.
void stepped(struct table *t) {
  struct node *WEAVEC_OWNED *p = &t->head[0];
  struct node *WEAVEC_OWNED n = *p;
  p = &t->head[1];
  *p = NULL;
  node_free(n); // expected-error {{'n' is given up while '*p' still owns its block [weavec-safe:owner-moved]}}
}
void stepped_on(struct table *t) {
  struct node *WEAVEC_OWNED *p = &t->head[0];
  struct node *WEAVEC_OWNED n = *p;
  p++;
  *p = NULL;
  node_free(n); // expected-error {{'n' is given up while '*p' still owns its block [weavec-safe:owner-moved]}}
}

// Two that borrow one slot: one of them takes the block.
void both(struct table *t) {
  struct node *WEAVEC_OWNED *p = &t->head[0];
  struct node *WEAVEC_OWNED a = *p;
  struct node *WEAVEC_OWNED b = *p;
  *p = NULL;
  node_free(b);
  node_free(a); // expected-error 1+ {{weavec-safe:}}
}

// What is assigned is still below the block.
void twice(struct table *t) {
  struct node *WEAVEC_OWNED *p = &t->head[0];
  struct node *WEAVEC_OWNED n = *p;
  *p = (*p)->next; // expected-error {{'(*p)->next' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  free(n->next); // expected-error {{weavec-safe:stale-borrow}}
  n->next = NULL;
  node_free(n); // expected-error {{'n' is given up while '*p' still owns its block [weavec-safe:owner-moved]}}
}

void still_below(struct table *t) {
  struct node *WEAVEC_OWNED *p = &t->head[0];
  struct node *WEAVEC_OWNED n = *p;
  *p = (*p)->next; // expected-error {{'(*p)->next' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  node_free(n); // expected-error 1+ {{weavec-safe:}}
}

// Two names of one slot.
void alias(struct table *t) {
  struct node *WEAVEC_OWNED *p = &t->head[0];
  struct node *WEAVEC_OWNED *q = &t->head[0];
  struct node *WEAVEC_OWNED a = *p;
  struct node *WEAVEC_OWNED b = *q;
  *q = NULL;
  *p = NULL; // expected-error {{weavec-safe:stale-borrow}}
  node_free(b);
  node_free(a); // expected-error 1+ {{weavec-safe:}}
}

void clear(struct table *t);
void called(struct table *t) {
  struct node *WEAVEC_OWNED *p = &t->head[0];
  struct node *WEAVEC_OWNED n = *p;
  clear(t);
  *p = NULL;
  node_free(n); // expected-error 1+ {{weavec-safe:}}
}
#endif

static void push(struct table *t, const char *key) {
  struct node *WEAVEC_OWNED n = calloc(1, sizeof *n);
  if (!n)
    abort();
  n->key = strdup(key);
  n->next = t->head[key[0] & 3];
  t->head[key[0] & 3] = n;
  t->count++;
}

int main(void) {
  struct table *WEAVEC_OWNED t = calloc(1, sizeof *t);
  if (!t)
    return 1;
  push(t, "a1");
  push(t, "e1");
  push(t, "a2");
  push(t, "b1");
  int ok = del(t, "e1") == 1 && del(t, "e1") == 0 && t->count == 3 &&
           take(t, 'b') == 2 && prune(t, 'a') == 2 &&
           t->head['a' & 3] == NULL;
  for (int i = 0; i < 4; i++) {
    if (t->head[i]) {
      node_free(t->head[i]);
      t->head[i] = NULL;
    }
  }
  free(t);
  return ok ? 0 : 2;
}
