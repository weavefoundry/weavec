// What a pointer to an owner leads to ends with a call that may change it,
// however the owner is reached.
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify %s
// expected-note@* 0+ {{}}
#include <stdlib.h>
#include <weavec.h>

struct node {
  struct node *WEAVEC_OWNED next;
  int count;
};
struct table {
  struct node *WEAVEC_OWNED head[4];
  int size;
};
void clear(struct table *t);
void clear_list(struct node *WEAVEC_OWNED n);
void show(const struct table *t);

int direct(struct table *t) {
  struct node *n = t->head[0];
  clear(t);
  return n->count; // expected-error {{'n' was taken from 't' before the call to 'clear', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
}

int by_link(struct table *t) {
  struct node *WEAVEC_OWNED *p = &t->head[0];
  struct node *n = *p;
  clear(t);
  return n->count; // expected-error {{'n' was taken from 't' before the call to 'clear', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
}

int by_local(void) {
  struct table t = {0};
  struct node *WEAVEC_OWNED *p = &t.head[0];
  struct node *n = *p;
  clear(&t);
  int count = n->count; // expected-error {{weavec-safe:stale-borrow}}
  for (int i = 0; i < 4; i++) {
    clear_list(t.head[i]);
    t.head[i] = NULL;
  }
  return count;
}

// The link itself stays, and a reader changes nothing.
int link(struct table *t) {
  struct node *WEAVEC_OWNED *p = &t->head[0];
  clear(t);
  return *p ? (*p)->count : 0;
}
int reader(struct table *t) {
  struct node *WEAVEC_OWNED *p = &t->head[0];
  struct node *n = *p;
  show(t);
  return n ? n->count : t->size;
}
