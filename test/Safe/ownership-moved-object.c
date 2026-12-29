// RFC 0043 amendment 214: an element that moved within an array of owners may be
// told its new place before the old one is cleared.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>

struct timer {
  long due;
  int slot;
  struct timer *WEAVEC_OWNED next;
};
struct timers {
  struct timer *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(capacity) heap;
  int count, capacity;
  int at;
};

// The object is told its new place before the old one is cleared.
void up(struct timers *t, int at, long due) {
  while (at > 0 && t->heap[(at - 1) / 2]->due > due) {
    t->heap[at] = t->heap[(at - 1) / 2];
    t->heap[at]->slot = at;
    t->heap[(at - 1) / 2] = NULL;
    at = (at - 1) / 2;
  }
}
// The old place is read before it is cleared, or it is not cleared.
void reads(struct timers *t, int a, int b) {
// expected-error@+1 {{'t->heap[b]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  t->heap[a] = t->heap[b]; // bad
  t->heap[a]->due = t->heap[b]->due;
  t->heap[b] = NULL;
}
void other(struct timers *t, int a, int b, int c) {
// expected-error@+1 {{'t->heap[b]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  t->heap[a] = t->heap[b]; // bad
  t->heap[c]->slot = a;
  t->heap[b] = NULL;
}
void link(struct timers *t, int a, int b) {
// expected-error@+1 {{'t->heap[b]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  t->heap[a] = t->heap[b]; // bad
  t->heap[a]->next = NULL;
  t->heap[b] = NULL;
}
void never(struct timers *t, int a, int b) {
// expected-error@+1 {{'t->heap[b]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  t->heap[a] = t->heap[b]; // bad
  t->heap[a]->slot = a;
}
// The number says which place the old one is.
void by_member(struct timers *t, struct timers *u) {
// expected-error@+1 {{'t->heap[u->at]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  t->heap[t->at] = t->heap[u->at]; // bad
  t->heap[u->at + 0]->slot = 0;
  t->heap[u->at] = NULL;
}
struct ring {
  struct ring *WEAVEC_BORROWED peer;
  struct item *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(16) items;
  int at;
};
struct item {
  int at;
};
void same_name(struct ring *r, struct item *index) {
// expected-error@+1 {{'r->items[index->at]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  r->items[0] = r->items[index->at]; // bad
  r->items[0]->at = 3;
  r->items[index->at] = NULL;
}
