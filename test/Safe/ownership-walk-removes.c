// Nodes are taken out of a list, or moved to another, as the list is walked
// (RFC 0043, amendment 150): `next = n->next;` points past the node that goes,
// at a block that its new place owns.
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify %s
#include <stdlib.h>
#include <weavec.h>

struct t {
  int id, wait;
  struct t *WEAVEC_OWNED next;
  struct t *prev;
};
struct ts {
  struct t *WEAVEC_OWNED first;
  struct t *last;
};
struct sched {
  struct ts ready, waiting;
};

// By its links.
void by_links(struct ts *s) {
  struct t *t, *next;
  for (t = s->first; t; t = next) {
    next = t->next;
    if (--t->wait == 0) {
      if (t->next)
        t->next->prev = t->prev;
      else
        s->last = t->prev;
      if (t->prev)
        t->prev->next = t->next;
      else
        s->first = t->next;
      free(t);
    }
  }
}

// With both neighbors in locals.
void by_locals(struct ts *s) {
  struct t *t = s->first;
  while (t) {
    struct t *next = t->next, *prev = t->prev;
    if (--t->wait == 0) {
      if (next)
        next->prev = prev;
      else
        s->last = prev;
      if (prev)
        prev->next = next;
      else
        s->first = next;
      free(t);
    }
    t = next;
  }
}

// By a function.
static void take(struct ts *s, struct t *t) {
  if (t->next)
    t->next->prev = t->prev;
  else
    s->last = t->prev;
  if (t->prev)
    t->prev->next = t->next;
  else
    s->first = t->next;
  t->next = NULL;
  t->prev = NULL;
}
void by_call(struct ts *s) {
  for (struct t *t = s->first, *next; t; t = next) {
    next = t->next;
    if (--t->wait == 0) {
      take(s, t);
      free(t);
    }
  }
}

// To the end, or the start, of another list.
void moved(struct sched *s) {
  struct t *t, *next;
  for (t = s->waiting.first; t; t = next) {
    next = t->next;
    if (--t->wait == 0) {
      if (t->next)
        t->next->prev = t->prev;
      else
        s->waiting.last = t->prev;
      if (t->prev)
        t->prev->next = t->next;
      else
        s->waiting.first = t->next;
      t->next = NULL;
      if (s->ready.first == NULL)
        s->ready.first = t;
      else
        s->ready.last->next = t;
      s->ready.last = t;
    }
  }
}
void stacked(struct sched *s) {
  struct t *t, *next;
  for (t = s->waiting.first; t; t = next) {
    next = t->next;
    if (--t->wait == 0) {
      if (t->next)
        t->next->prev = t->prev;
      if (t->prev)
        t->prev->next = t->next;
      else
        s->waiting.first = t->next;
      t->next = s->ready.first;
      s->ready.first = t;
    }
  }
}

// One local that looks for a node, and then holds a new one.
struct t *found_or_made(struct ts *s, int id) {
  struct t *n;
  for (n = s->first; n; n = n->next)
    if (n->id == id)
      return n;
  if ((n = calloc(1, sizeof *n)) == NULL)
    abort();
  n->id = id;
  n->next = s->first;
  s->first = n;
  return n;
}

// (A struct in a struct, as a macro reaches it.)
static void clear(struct sched *s) {
  (&s->ready)->first = NULL;
  s->ready.last = NULL;
  (&s->waiting)->first = NULL;
  s->waiting.last = NULL;
}
static void drain(struct ts *s) {
  while (s->first) {
    struct t *t = s->first;
    s->first = t->next;
    free(t);
  }
}
void cleared(void) {
  struct sched s;
  clear(&s);
  drain(&s.ready);
  drain(&s.waiting);
}

// What `next` points to goes with the rest of the list.
void all_go(struct ts *s) {
  for (struct t *t = s->first, *next; t; t = next) { // expected-error {{'next' was taken from 's' before the call to 'drain', which may release or replace what 's' owns}} expected-note {{'weavec explain stale-borrow' explains this rule}}
    next = t->next;
    if (t->prev)
      t->prev->next = next;
    else
      s->first = next;
    free(t);
    if (next && next->wait)
      drain(s); // expected-note {{take 'next' again after the call}}
  }
}

// `next` was read before the link was assigned.
void another_link(struct ts *s, struct ts *o) {
  for (struct t *t = s->first, *next; t; t = next) { // expected-error {{'next' points into what 's->first->next' owned before it was replaced}}
    next = t->next;
    t->next = o->first; // expected-note {{the block was given up here}}
    o->first = NULL;
    if (t->prev)
      t->prev->next = t->next;
    else
      s->first = t->next;
    free(t);
  }
}

// The other child goes up, and this one is released.
struct b {
  int id;
  struct b *WEAVEC_OWNED left;
  struct b *WEAVEC_OWNED right;
};
void other_child(struct b *t, struct b *WEAVEC_OWNED *at) {
  if (t->left == NULL)
    return;
  t->left->left = NULL;
  t->left->right = NULL;
  struct b *next = t->left;
  *at = t->right;
  free(t->left); // expected-note {{the block was given up here}}
  free(t);
  next->id++; // expected-error {{'next' points into what 't->left' owned before it was released by 'free'}}
}
