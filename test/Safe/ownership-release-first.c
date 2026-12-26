// RFC 0043 amendment 47: a block is released through a local before the place
// it was read from is assigned: `free(n); l->head = NULL;`.
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify %s
// expected-note@* 0+ {{}}
#include <stdlib.h>
#include <weavec.h>

struct item {
  int v;
};
struct shelf {
  struct item *WEAVEC_OWNED top;
  struct item *WEAVEC_OWNED slots[4];
};
struct tree {
  struct tree *WEAVEC_OWNED child[4];
  int count;
};

void one(struct shelf *s) {
  struct item *n = s->top;
  if (n) {
    free(n);
    s->top = NULL;
  }
}
void element(struct shelf *s, int i) {
  struct item *n = s->slots[i];
  if (n && n->v) {
    free(n);
    s->slots[i] = NULL;
  }
}
void replaced(struct shelf *s, struct item *WEAVEC_OWNED x) {
  struct item *n = s->top;
  free(n);
  s->top = x;
}
void tree_free(struct tree *WEAVEC_OWNED t) {
  if (!t)
    return;
  for (int i = 0; i < 4; i++)
    tree_free(t->child[i]);
  free(t);
}
int tree_remove(struct tree *t, const char *word) {
  if (!*word)
    return 1;
  int i = *word & 3;
  struct tree *next = t->child[i];
  if (!next || !tree_remove(next, word + 1))
    return 0;
  if (--next->count == 0) {
    tree_free(next);
    t->child[i] = NULL;
  }
  return 1;
}

// What reads the block, or the place, in between.
int after(struct shelf *s) {
  struct item *n = s->top;
  free(n);
  s->top = NULL;
  return n->v; // expected-error {{'n' is used after it was released by 'free'}}
}
int beside(struct shelf *s) {
  struct item *n = s->top, *b = s->top;
  free(n);
  s->top = NULL;
  return b->v; // expected-error {{weavec-safe:stale-borrow}}
}
int between(struct shelf *s) {
  struct item *n = s->top;
  free(n);
  int v = s->top->v; // expected-error {{weavec-safe:owner-moved}}
  s->top = NULL;
  return v;
}
void twice(struct shelf *s) {
  struct item *n = s->top;
  free(n);
  s->top = NULL;
  free(n); // expected-error {{'n' is used after it was released by 'free'}}
}
void another(struct shelf *s, int i, int j) {
  struct item *n = s->slots[i]; // expected-error {{weavec-safe:owner-slot}}
  free(n);
  s->slots[j] = NULL;
}
