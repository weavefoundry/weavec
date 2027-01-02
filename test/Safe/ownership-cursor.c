// RFC 0043 amendment 73: a cursor that walks a list in a loop borrows below
// the list, and a change of another list leaves it.
// RUN: %weavec_cc -DACCEPT -fsyntax-only %s
// RUN: %weavec_cc -fsyntax-only -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>

WEAVEC_SAFE_FILE;

typedef struct task task_t;
struct task {
  int wakeup;
  task_t *WEAVEC_OWNED next;
};
struct lists {
  task_t *WEAVEC_OWNED ready;
  task_t *WEAVEC_OWNED sleeping;
  int clock;
};
void enqueue(task_t *WEAVEC_OWNED *list, task_t *WEAVEC_OWNED t);
void drain(task_t *WEAVEC_OWNED *list);

// Moves the tasks whose time has come to the other list.
void wake(struct lists *s) {
  task_t *WEAVEC_OWNED *link = &s->sleeping;
  while (*link) {
    task_t *t = *link;
    if (t->wakeup <= s->clock) {
      *link = t->next;
      t->next = NULL;
      enqueue(&s->ready, t);
    } else {
      link = &t->next;
    }
  }
}
void walk(struct lists *s) {
  task_t *WEAVEC_OWNED *link = &s->sleeping;
  while (*link) {
    drain(&s->ready);
    link = &(*link)->next;
  }
}

#ifndef ACCEPT
// What the list holds now is in the other one.
int moved(struct lists *s) {
  task_t *t = NULL;
  for (task_t *WEAVEC_OWNED *link = &s->sleeping; *link; link = &t->next)
    t = *link;
  s->ready = s->sleeping; // expected-error {{'s->ready' is assigned over while it may still own its block}}
  s->sleeping = NULL;
  drain(&s->ready);
  return t ? t->wakeup : 0; // expected-error {{'t' points into what 's->ready' owned before it was replaced}}
}
int moved_slot(struct lists *s) {
  task_t *WEAVEC_OWNED *link = &s->sleeping;
  while (*link)
    link = &(*link)->next;
  s->ready = s->sleeping; // expected-error {{'s->ready' is assigned over while it may still own its block}}
  s->sleeping = NULL;
  drain(&s->ready);
  return *link != NULL; // expected-error {{'link' points into what 's->ready' owned before it was replaced}}
}
// The list it walks.
void same(struct lists *s) {
  task_t *WEAVEC_OWNED *link = &s->sleeping;
  while (*link) { // expected-error {{'link' points into what 's->sleeping' owned before it was replaced [weavec-safe:stale-borrow]}}
    link = &(*link)->next;
    drain(&s->sleeping);
  }
}
void all(struct lists *s, void (*change)(struct lists *s)) {
  task_t *WEAVEC_OWNED *link = &s->sleeping;
  while (*link) { // expected-error {{'link' was taken from 's' before the call to}}
    link = &(*link)->next;
    change(s);
  }
}
// A node read through it.
int below(struct lists *s) {
  task_t *WEAVEC_OWNED *link = &s->sleeping;
  const task_t *last = NULL;
  while (*link) {
    last = *link;
    link = &(*link)->next;
  }
  drain(&s->sleeping);
  return last ? last->wakeup : 0; // expected-error {{'last' points into what 's->sleeping' owned before it was replaced [weavec-safe:stale-borrow]}}
}
#endif
