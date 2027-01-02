// RFC 0043 amendment 169: an owner that gave its block up may be given to a
// function of another file to be filled again; a call that one arm of a '?:'
// makes says with its result what it left; and what a local lends to a call
// that fills it is followed after the block is stored.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>

struct db;
int db_open(const char *path, struct db *WEAVEC_OWNED_IF(return == 0) *out);
int db_close(struct db *WEAVEC_OWNED db);
int db_size(const struct db *db);
void db_make(struct db *WEAVEC_OWNED *out);
struct holder {
  struct db *WEAVEC_OWNED db;
  int size;
};

int reopen(const char *path) {
  struct db *db;
  if (db_open(path, &db) != 0)
    return 1;
  db_close(db);
  if (db_open(path, &db) != 0)
    return 1;
  return db_close(db);
}

int each(const char *path) {
  struct db *db;
  int all = 0;
  while (db_open(path, &db) == 0) {
    all += db_size(db);
    db_close(db);
  }
  return all;
}

int made(void) {
  struct db *db;
  db_make(&db);
  db_close(db);
  db_make(&db);
  return db_close(db);
}

// Not one that may still have its block.
int kept(const char *path, int close) {
  struct db *db;
  if (db_open(path, &db) != 0)
    return 1;
  if (close)
    db_close(db);
  if (db_open(path, &db) != 0) // expected-error {{'db' is used after it may have been moved to 'db_close' [weavec-safe:owner-moved]}}
    return 1; // expected-error {{returning while 'db' may still own its block, when 'close' is 0 [weavec-safe:owner-leak]}}
  return db_close(db);
}

// Nor one that is read in the same call.
int read_too(const char *path) {
  struct db *db;
  if (db_open(path, &db) != 0)
    return 1;
  db_close(db);
  return db_size(db); // expected-error {{'db' is used after it was moved to 'db_close' [weavec-safe:owner-moved]}}
}

// Nor one that a function of this file reads.
static void replace(struct db *WEAVEC_OWNED *at) {
  db_close(*at);
  db_make(at);
}
void replaced(void) {
  struct db *db;
  db_make(&db);
  db_close(db);
  replace(&db); // expected-error {{'db' is used after it was moved to 'db_close' [weavec-safe:owner-moved]}}
  db_close(db);
}

int only_if(const char *path, int depth) {
  struct db *db;
  int rc = depth < 10 ? db_open(path, &db) : -1;
  if (rc != 0)
    return rc;
  return db_close(db);
}

// The other arm says that it succeeded.
int either(const char *path, int depth) {
  struct db *db;
  int rc = depth < 10 ? db_open(path, &db) : 0;
  if (rc != 0)
    return rc;
  return db_close(db);
}

int leaks(const char *path, int depth) {
  struct db *db;
  int rc = depth < 10 ? db_open(path, &db) : -1;
  if (rc != 0)
    return rc;
  return 0; // expected-error {{returning while 'db' may still own its block [weavec-safe:owner-leak]}}
}

static void hold(struct holder *h, struct db *WEAVEC_OWNED db) {
  if (h->db)
    db_close(h->db);
  h->db = db;
}

void stored(struct holder *h, const char *path) {
  struct db *db;
  if (db_open(path, &db) != 0)
    return;
  hold(h, db);
  h->size = db_size(db);
}

int stored_and_gone(struct holder *h, const char *path) {
  struct db *db;
  if (db_open(path, &db) != 0)
    return 1;
  hold(h, db);
  hold(h, NULL);
  return db_size(db); // expected-error {{'db' was taken from 'h' before the call to 'hold'}}
}

// Filled again, it is an owner again.
int stored_twice(struct holder *h, const char *path) {
  struct db *db;
  if (db_open(path, &db) != 0)
    return 1;
  hold(h, db);
  if (db_open(path, &db) != 0)
    return 1;
  hold(h, NULL);
  const int size = db_size(db);
  db_close(db);
  return size;
}
int stored_twice_lost(struct holder *h, const char *path) {
  struct db *db;
  if (db_open(path, &db) != 0)
    return 1;
  hold(h, db);
  if (db_open(path, &db) != 0)
    return 1;
  return 0; // expected-error {{returning while 'db' may still own its block [weavec-safe:owner-leak]}}
}

struct page {
  int number;
  int hits;
};
struct cache {
  struct page *WEAVEC_OWNED head;
};
static int add_page(struct cache *c, int number, struct page **out) {
  struct page *old = c->head;
  c->head = NULL;
  free(old);
  struct page *p = calloc(1, sizeof *p);
  if (!p)
    return -1;
  p->number = number;
  c->head = p;
  *out = p;
  return 0;
}
int cache_hit(struct cache *c, int number) {
  struct page *p = c->head;
  if (!p || p->number != number)
    if (add_page(c, number, &p) != 0)
      return -1;
  return ++p->hits;
}
// One that sets it with some results only, or whose result nobody looks at.
static int add_some(struct cache *c, int number, struct page **out) {
  if (add_page(c, number, out) != 0)
    return -1;
  if (number > 3)
    *out = NULL;
  return 0;
}
int cache_some(struct cache *c, int number) {
  struct page *p = c->head;
  if (!p || p->number != number)
    if (add_some(c, number, &p) != 0)
      return -1;
  return p ? ++p->hits : 0;
}
int cache_failed(struct cache *c, int number) {
  struct page *p = c->head;
  if (!p)
    return 0;
  if (add_page(c, number, &p) != 0) // expected-note {{'add_page' may leave 'p' as it was: give it the address of another pointer, and assign 'p' from that one after the call}}
    return p->hits; // expected-error {{'p' was taken from 'c' before the call to 'add_page'}}
  return ++p->hits;
}
static void add_quiet(struct cache *c, int number, struct page **out) {
  free(c->head);
  c->head = calloc(1, sizeof *c->head);
  if (!c->head)
    return;
  c->head->number = number;
  *out = c->head;
}
int cache_quiet(struct cache *c, int number) {
  struct page *p = c->head;
  add_quiet(c, number, &p);
  return p ? ++p->hits : 0; // expected-error {{'p' was taken from 'c' before the call to 'add_quiet'}}
}
