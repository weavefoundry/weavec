// RFC 0064 amendment 13: a share that was counted keeps its block, after the
// lock was given back too.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <pthread.h>
#include <stdlib.h>
#include <weavec.h>

struct config {
  _Atomic int WEAVEC_REFCOUNT refs;
  int port;
};
struct holder {
  struct config *WEAVEC_OWNED c;
};
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static struct config *WEAVEC_OWNED current;

void config_drop(struct config *WEAVEC_OWNED c) {
  if (c && --c->refs == 0)
    free(c);
}

struct config *WEAVEC_OWNED config_share(void) {
  struct config *c;
  pthread_mutex_lock(&lock);
  c = current;
  if (c)
    c->refs++;
  pthread_mutex_unlock(&lock);
  return c;
}

int used(void) {
  pthread_mutex_lock(&lock);
  struct config *c = current;
  if (!c) {
    pthread_mutex_unlock(&lock);
    return 0;
  }
  c->refs++;
  pthread_mutex_unlock(&lock);
  int port = c->port;
  config_drop(c);
  return port;
}

int given_up(void) {
  pthread_mutex_lock(&lock);
  struct config *c = current;
  if (!c) {
    pthread_mutex_unlock(&lock);
    return 0;
  }
  c->refs++;
  pthread_mutex_unlock(&lock);
  config_drop(c);
  return c->port; // expected-error {{'c' points into what 'lock' guards, which was given back [weavec-safe:stale-borrow]}}
}

int stored(struct holder *h) {
  pthread_mutex_lock(&lock);
  struct config *c = current;
  if (!c) {
    pthread_mutex_unlock(&lock);
    return 0;
  }
  c->refs++;
  pthread_mutex_unlock(&lock);
  config_drop(h->c);
  h->c = c;
  config_drop(h->c);
  h->c = NULL;
  return c->port; // expected-error {{'c' points into what 'lock' guards, which was given back [weavec-safe:stale-borrow]}}
}

int counted_sometimes(int x) {
  pthread_mutex_lock(&lock);
  struct config *c = current;
  if (!c) {
    pthread_mutex_unlock(&lock);
    return 0;
  }
  if (x)
    c->refs++;
  pthread_mutex_unlock(&lock);
  int port = c->port; // expected-error {{'c' points into what 'lock' guards, which was given back [weavec-safe:stale-borrow]}}
  if (x)
    config_drop(c);
  return port;
}
