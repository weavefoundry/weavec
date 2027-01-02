// RFC 0043 amendment 349: 'w->root = w->focus = make();' gives the block to
// the place that owns it, whichever is written first.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdbool.h>
#include <stdlib.h>
#include <weavec.h>

struct pane {
  int key;
  struct pane *next;
};
struct window {
  struct pane *WEAVEC_OWNED root;
  struct pane *focus;
  struct pane *WEAVEC_OWNED spare;
};
static struct pane *WEAVEC_OWNED make(int key) {
  struct pane *p = calloc(1, sizeof *p);
  if (!p)
    abort();
  p->key = key;
  return p;
}
struct pane *last;

void both(struct window *w) {
  free(w->root);
  w->root = w->focus = make(1);
}
void other_way(struct window *w) {
  free(w->root);
  w->focus = w->root = make(1);
}
void global(struct window *w) {
  free(w->root);
  w->root = last = make(1);
}
void local(struct window *w) {
  free(w->root);
  struct pane *p;
  w->root = p = make(1);
  p->key = 2;
}
void renamed(struct window *w, struct window *v) {
  free(w->root);
  w->root = v->focus = make(1);
}

// Two owners: one block.
void twice(struct window *w) {
  free(w->root);
  free(w->spare);
  w->root = w->spare = make(1);
// expected-error@+1 {{'w->spare' is left moved when 'twice' returns [weavec-safe:owner-moved]}}
}
// The second target is read through the first.
struct link {
  struct link *WEAVEC_OWNED next;
  struct link *last;
  int k;
};
struct list {
  struct link *WEAVEC_OWNED head;
  struct link *tail;
};
void append(struct list *l) {
  struct link *n = calloc(1, sizeof *n);
  if (!n)
    return;
  if (!l->head)
    l->head = l->tail = n;
  else {
    l->tail->next = n;
    l->tail = n;
  }
}
