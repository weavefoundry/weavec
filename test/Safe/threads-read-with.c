// RFC 0067 amendment 20: what the program reads with a member that a lock
// guards is used too: the count that bounds a pointer, a union's tag.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <pthread.h>
#include <stdbool.h>
#include <stdlib.h>
#include <weavec.h>

struct pool {
  pthread_mutex_t lock;
  int n;
  bool *WEAVEC_COUNTED_BY(n) WEAVEC_OWNED busy;
};

// The pointer is only set before other threads have the pool, its count is not.
void grow(struct pool *p) {
  pthread_mutex_lock(&p->lock);
  if (p->n > 0)
    p->n--;
  pthread_mutex_unlock(&p->lock);
}
bool isBusy(const struct pool *p, int me) {
  return p->busy[me]; // expected-error {{'p->n', which 'p->busy' is read with, is used and 'p->lock' is not held here [weavec-safe:lock-held]}}
}
bool isBusyLocked(struct pool *p, int me) {
  pthread_mutex_lock(&p->lock);
  const bool busy = me < p->n && p->busy[me];
  pthread_mutex_unlock(&p->lock);
  return busy;
}
bool hasAny(const struct pool *p) { return p->busy != NULL; }

// Neither changes here: no lock is needed.
struct table {
  pthread_mutex_t lock;
  int n;
  int uses;
  int *WEAVEC_COUNTED_BY(n) WEAVEC_OWNED sizes;
};
int sizeAt(const struct table *t, int i) { return t->sizes[i]; }

enum kind { NUMBER, TEXT };
struct value {
  pthread_mutex_t lock;
  enum kind kind;
  union {
    long number WEAVEC_WHEN(NUMBER);
    double real WEAVEC_WHEN(TEXT);
  } as WEAVEC_TAGGED_BY(kind);
};
void become(struct value *v) {
  pthread_mutex_lock(&v->lock);
  v->kind = TEXT;
  pthread_mutex_unlock(&v->lock);
}
long numberOf(const struct value *v) {
  return v->as.number; // expected-error {{is not held here [weavec-safe:lock-held]}}
}
