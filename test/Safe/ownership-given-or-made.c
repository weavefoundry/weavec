// A node that a function was given on one path, and made on another: RFC
// 0043, amendment 352.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdbool.h>
#include <stdlib.h>
#include <weavec.h>
struct conn {
  int id;
  bool broken;
  struct conn *prev, *WEAVEC_OWNED next;
};
struct pool {
  struct conn *WEAVEC_OWNED head, *tail;
};
static void push(struct pool *p, struct conn *WEAVEC_OWNED c) {
  c->prev = NULL;
  c->next = p->head;
  if (p->head)
    p->head->prev = c;
  else
    p->tail = c;
  p->head = c;
}
static struct conn *WEAVEC_OWNED make(void) {
  struct conn *c = calloc(1, sizeof *c);
  if (!c)
    abort();
  return c;
}
void put1(struct pool *p, struct conn *WEAVEC_OWNED c) {
  if (c->broken) {
    free(c);
    c = make();
  }
  push(p, c);
}
void put3(struct pool *p, struct conn *WEAVEC_OWNED c) {
  if (c->broken) {
    free(c);
    push(p, make());
    return;
  }
  push(p, c);
}
void put4(struct pool *p, struct conn *WEAVEC_OWNED c) {
  if (c->broken) {
    free(c);
    c = make();
  }
  c->next = p->head;
  p->head = c;
}
void put5(struct pool *p, struct conn *WEAVEC_OWNED c) {
  if (c->broken) {
    c->id++;
    c = c;
  }
  free(c);
}
void put6(struct pool *p, struct conn *WEAVEC_OWNED c) {
  if (c->broken) {
    free(c);
    c = make();
  }
  free(c);
}

/* The node that the other path makes has a next one. */
static struct conn *WEAVEC_OWNED pair(void) {
  struct conn *c = make();
  c->next = make();
  return c;
}
void wrong1(struct pool *p, struct conn *WEAVEC_OWNED c) {
  if (c->broken) {
    free(c);
    c = pair();
  }
// expected-error@+1 {{'c->next' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  c->next = p->head;
  p->head = c;
}
void wrong2(struct conn *WEAVEC_OWNED c) {
  if (c->broken) {
    free(c);
    c = pair();
  }
// expected-error@+1 {{'c->next' may still own its block when 'c' is released [weavec-safe:owner-leak]}}
  free(c);
}
/* It was given one here. */
void wrong3(struct conn *WEAVEC_OWNED c) {
  if (c->broken)
    c->next = make();
// expected-error@+1 {{'c->next' may still own its block when 'c' is released [weavec-safe:owner-leak]}}
  free(c);
}
struct conn *WEAVEC_OWNED replaced(struct conn *WEAVEC_OWNED c, bool wanted) {
  if (c->broken) {
    free(c);
    c = wanted ? make() : NULL;
    if (!c)
      return NULL;
  }
  c->next = NULL;
  return c;
}
