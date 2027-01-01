// RFC 0064 amendment 15: the count is a struct of its own inside each object,
// and the functions that count are given its address.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdbool.h>
#include <stdlib.h>
#include <weavec.h>
typedef struct {
  int WEAVEC_REFCOUNT n;
} kref;
static inline void kref_init(kref *k) { k->n = 1; }
static inline void kref_get(kref *k) { k->n++; }
static inline bool kref_put(kref *WEAVEC_OWNED_IF(!return) k) {
  return --k->n == 0;
}
struct conn {
  int fd;
  kref ref;
  char *WEAVEC_OWNED name;
};
struct conn *WEAVEC_OWNED conn_new(void) {
  struct conn *c = calloc(1, sizeof *c);
  if (c)
    kref_init(&c->ref);
  return c;
}
struct conn *WEAVEC_OWNED conn_get(struct conn *c) {
  kref_get(&c->ref);
  return c;
}
void conn_put(struct conn *WEAVEC_OWNED c) {
  if (c && kref_put(&c->ref)) {
    free(c->name);
    free(c);
  }
}
struct holder {
  struct conn *WEAVEC_OWNED c;
};
void drop(struct holder *h) {
  conn_put(h->c);
  h->c = NULL;
}
void drop2(struct holder *h) {
  if (h->c && kref_put(&h->c->ref)) {
    free(h->c->name);
    free(h->c);
  }
  h->c = NULL;
}
void set(struct holder *h, struct conn *c) {
  kref_get(&c->ref);
  conn_put(h->c);
  h->c = c;
}
// expected-error@+1 {{returning while 'c' may still own its block [weavec-safe:owner-leak]}}
void bad1(struct conn *WEAVEC_OWNED c) { kref_put(&c->ref); }
void bad2(struct conn *WEAVEC_OWNED c) {
  if (!kref_put(&c->ref)) {
// expected-error@+1 {{'c' is used after it was moved to 'kref_put' [weavec-safe:owner-moved]}}
    free(c->name);
    free(c);
  }
// expected-error@+1 {{returning while 'c' may still own its block [weavec-safe:owner-leak]}}
}
// expected-error@+1 {{'kref_get(&c->ref)' counts a share of 'c' that no owner takes before 'bad3' returns [weavec-safe:owner-count]}}
void bad3(struct conn *c) { kref_get(&c->ref); }
void bad4(struct conn *c) {
// expected-error@+1 {{argument 1 of 'kref_put' is an owner and '&c->ref' is borrowed for this call [weavec-safe:owner-source]}}
  if (kref_put(&c->ref)) {
    free(c->name);
// expected-error@+1 {{'c' is released by 'free' and is not an owner [weavec-safe:owner-source]}}
    free(c);
  }
// expected-error@+1 {{'c->name' is left moved when 'bad4' returns [weavec-safe:owner-moved]}}
}
// expected-error@+1 {{the result of 'bad5' is an owner and 'c' is borrowed for this call [weavec-safe:owner-source]}}
struct conn *WEAVEC_OWNED bad5(struct conn *c) { return c; }
int bad6(struct conn *WEAVEC_OWNED c) {
  if (kref_put(&c->ref)) {
    free(c->name);
    free(c);
    return 0;
  }
// expected-error@+1 {{'c' is used after it was moved to 'kref_put' [weavec-safe:owner-moved]}}
  return c->fd;
}
