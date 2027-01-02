// RFC 0043 amendment 143: a block stored through a local that points into what a
// parameter points to, and what a function took by the pointer it returns.
// RUN: %weavec_cc -fweavec-safe -fsyntax-only -Xclang -verify %s
#include <stdlib.h>
#include <weavec.h>

struct entry {
  struct entry *WEAVEC_OWNED chain;
  size_t hash;
};
struct table {
  struct entry *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(size) buckets;
  size_t size;
};
struct dict {
  struct table tables[2];
  int growing;
  struct table *other;
};

void through_slot(struct table *t, struct entry *WEAVEC_OWNED WEAVEC_ESCAPES e) {
  struct entry **bucket = &t->buckets[e->hash & (t->size - 1)];
  e->chain = *bucket;
  *bucket = e;
}
void through_table(struct dict *d,
                   struct entry *WEAVEC_OWNED WEAVEC_ESCAPES e) {
  struct table *t = &d->tables[d->growing];
  size_t i = e->hash & (t->size - 1);
  e->chain = t->buckets[i];
  t->buckets[i] = e;
}
void through_both(struct dict *d, struct entry *WEAVEC_OWNED WEAVEC_ESCAPES e) {
  struct table *t;
  if (d->growing)
    t = &d->tables[1];
  else
    t = &d->tables[0];
  struct entry **bucket = &t->buckets[e->hash & (t->size - 1)];
  e->chain = *bucket;
  *bucket = e;
}

// A reference may lead to anything, such as what ends before the block.
void through_reference(struct dict *d,
                       struct entry *WEAVEC_OWNED WEAVEC_ESCAPES e) { // expected-error {{'e' is declared WEAVEC_OWNED WEAVEC_ESCAPES, and is not below another parameter on every path when 'through_reference' returns}} expected-note {{a caller goes on using what it gave}} expected-note {{explains this rule}}
  struct table *t = d->other;
  size_t i = e->hash & (t->size - 1);
  e->chain = t->buckets[i];
  t->buckets[i] = e;
}
// Released after it was stored.
void released(struct table *t, struct entry *WEAVEC_OWNED WEAVEC_ESCAPES e) { // expected-error {{'e' is declared WEAVEC_OWNED WEAVEC_ESCAPES, and is not below another parameter on every path when 'released' returns}} expected-note {{a caller goes on using what it gave}}
  struct entry **bucket = &t->buckets[0];
  if (*bucket)
    abort();
  *bucket = e;
  free(t->buckets[0]);
  t->buckets[0] = NULL;
}

// Not taken where it returns -1: its chain is as the caller gave it.
int insert(struct table *t, struct entry *WEAVEC_OWNED_IF(return == 0) e) {
  if (t->size == 0)
    return -1;
  struct entry **bucket = &t->buckets[e->hash & (t->size - 1)];
  e->chain = *bucket;
  *bucket = e;
  return 0;
}

struct value {
  int x;
};
struct pair {
  struct value *WEAVEC_OWNED value;
  size_t hash;
};
struct pair *WEAVEC_OWNED pair_new(struct value *WEAVEC_OWNED_IF(return) value) {
  struct pair *p = malloc(sizeof *p);
  if (!p)
    return NULL;
  p->hash = 0;
  p->value = value;
  return p;
}
struct pair *WEAVEC_OWNED
pair_new_at_once(struct value *WEAVEC_OWNED_IF(return) value) {
  struct pair *p = malloc(sizeof *p);
  if (p) {
    p->hash = 0;
    p->value = value;
  }
  return p;
}
struct pair *WEAVEC_OWNED pair_lost(struct value *WEAVEC_OWNED_IF(return) value) {
  struct pair *p = calloc(1, sizeof *p);
  if (p)
    p->hash = 0;
  return p; // expected-error {{returning a pointer while 'value' may still own its block, which 'WEAVEC_OWNED_IF(return)' says that the function took [weavec-safe:owner-leak]}} expected-note {{release 'value' or store it in an owner}}
}
