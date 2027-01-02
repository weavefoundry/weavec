// RFC 0067 amendment 25: a helper that is given a table whose lock is held and
// one of its nodes, as the lists of a cache need.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <pthread.h>
#include <stdlib.h>
#include <weavec.h>

struct entry {
  struct entry *WEAVEC_OWNED chain;
  struct entry *next, *prev;
  int id;
};
struct table {
  pthread_mutex_t lock;
  struct entry *WEAVEC_OWNED chain;
  struct entry *first, *last;
};

static void unlinkUse(struct table *WEAVEC_LOCKED t,
                      struct entry *WEAVEC_ESCAPES e) {
  if (e->prev)
    e->prev->next = e->next;
  else
    t->first = e->next;
  if (e->next)
    e->next->prev = e->prev;
  else
    t->last = e->prev;
  e->prev = e->next = NULL;
}
static void linkUse(struct table *WEAVEC_LOCKED t,
                    struct entry *WEAVEC_ESCAPES e) {
  e->prev = t->last;
  e->next = NULL;
  if (t->last)
    t->last->next = e;
  else
    t->first = e;
  t->last = e;
}

int touch(struct table *t, int id) {
  pthread_mutex_lock(&t->lock);
  struct entry *e = t->chain;
  while (e && e->id != id)
    e = e->chain;
  if (e) {
    unlinkUse(t, e);
    linkUse(t, e);
  }
  pthread_mutex_unlock(&t->lock);
  return e != NULL;
}

// A new one goes into the lists, then into the chain.
int add(struct table *t, int id) {
  struct entry *e = calloc(1, sizeof *e);
  if (!e)
    return -1;
  e->id = id;
  pthread_mutex_lock(&t->lock);
  linkUse(t, e);
  e->chain = t->chain;
  t->chain = e;
  pthread_mutex_unlock(&t->lock);
  return 0;
}

// Of another table, or anyone's.
void wrong(struct table *t, struct table *other) {
  pthread_mutex_lock(&t->lock);
  pthread_mutex_lock(&other->lock);
  struct entry *e = other->chain;
  if (e)
    linkUse(t, e); // expected-error {{nothing says that 'e' is one of those in 't', which the call takes it for [weavec-safe:thread-share]}}
  pthread_mutex_unlock(&other->lock);
  pthread_mutex_unlock(&t->lock);
}
void given(struct table *t, struct entry *WEAVEC_ESCAPES e) {
  pthread_mutex_lock(&t->lock);
  linkUse(t, e); // expected-error {{nothing says that 'e' is one of those in 't', which the call takes it for [weavec-safe:thread-share]}}
  pthread_mutex_unlock(&t->lock);
}
