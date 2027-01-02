// RFC 0064 amendment 12: a local that finds an object, counts a share of it and
// gives that away only borrows: it needs no annotation, whatever it tests first.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>

struct page {
  unsigned WEAVEC_REFCOUNT shares;
  int number;
  struct page *WEAVEC_OWNED next;
};
struct cache {
  struct page *WEAVEC_OWNED first;
};
struct holder {
  struct page *WEAVEC_OWNED page;
  struct page *WEAVEC_OWNED other;
};

void put(struct page *WEAVEC_OWNED p);

struct page *WEAVEC_OWNED get(struct cache *c) {
  struct page *p = c->first;
  if (!p)
    return NULL;
  p->shares++;
  return p;
}

int get_into(struct cache *c, struct page *WEAVEC_OWNED *out) {
  struct page *p = c->first;
  if (!p)
    return 1;
  p->shares++;
  *out = p;
  return 0;
}

struct page *WEAVEC_OWNED numbered(struct cache *c, int n) {
  struct page *p = c->first;
  if (!p)
    return NULL;
  p->shares++;
  if (n)
    return p;
  p->number = 1;
  return p;
}

void keep(struct cache *c, struct holder *h) {
  struct page *p = c->first;
  if (!p)
    return;
  p->shares += 2;
  put(h->page);
  put(h->other);
  h->page = p;
  h->other = p;
}

// One that takes the block out counts nothing.
struct page *WEAVEC_OWNED pop(struct cache *c) {
  struct page *p = c->first;
  if (!p)
    return NULL;
  c->first = p->next;
  p->next = NULL;
  return p;
}

struct page *WEAVEC_OWNED forgot(struct cache *c) {
  struct page *p = c->first;
  if (!p)
    return NULL;
  return p; // expected-error {{'c->first' is left moved when 'forgot' returns [weavec-safe:owner-moved]}}
}

struct page *WEAVEC_OWNED sometimes(struct cache *c, int n) {
  struct page *p = c->first;
  if (!p)
    return NULL;
  if (n)
    p->shares++; // expected-error {{'p->shares++' counts a share of 'p' that no owner takes on some path before 'p' goes out of scope [weavec-safe:owner-count]}}
  return p; // expected-error {{the result of 'sometimes' is an owner and 'p' is a borrow, not an owner [weavec-safe:owner-source]}}
}
