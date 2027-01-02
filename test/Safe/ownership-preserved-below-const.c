// RFC 0043 amendment 370: what is reached through a pointer to const is given
// to a function that says it releases nothing of it
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>

typedef struct blob {
  int WEAVEC_REFCOUNT refs;
  char *WEAVEC_OWNED bytes;
} blob;
typedef struct entry {
  blob *WEAVEC_OWNED data;
  struct entry *WEAVEC_OWNED next;
} entry;
typedef struct table {
  size_t n;
  entry * WEAVEC_OWNED * WEAVEC_OWNED WEAVEC_COUNTED_BY(n) all;
} table;
typedef struct store {
  size_t n;
  entry *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) items;
} store;

// Counts one up, and releases nothing of what it is given.
blob *WEAVEC_OWNED blob_ref(blob *WEAVEC_PRESERVES b);
// May release it, as far as this file knows.
blob *WEAVEC_OWNED blob_copy(blob *b);
// May move the table.
int table_add(table *WEAVEC_PRESERVES t);

blob *WEAVEC_OWNED of_entry(const entry *e) { return blob_ref(e->data); }
blob *WEAVEC_OWNED of_item(const store *s, size_t i) {
  return blob_ref(s->items[i].data);
}
blob *WEAVEC_OWNED of_next(const entry *e) {
  return e->next ? blob_ref(e->next->data) : NULL;
}
// expected-error@+1 {{'e->data' is reached through a pointer to const, and 'blob_copy' may change the owners below what it points to [weavec-safe:owner-path]}}
blob *WEAVEC_OWNED copied(const entry *e) { return blob_copy(e->data); }

struct holder {
  table *WEAVEC_OWNED t;
};
// expected-error@+1 {{'h->t' is reached through a pointer to const, and 'table_add' may change the owners below what it points to [weavec-safe:owner-path]}}
int adds(const struct holder *h) { return table_add(h->t); }
