// RFC 0043 amendment 220: a function of the file that sets a pointer of its
// caller with some of its results, and releases what it pointed to with all.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
struct page { int number, hits; };
struct cache { struct page *WEAVEC_OWNED head; };
int put(struct cache *c, int number, struct page **out);
static int add(struct cache *c, int number, struct page **out) { free(c->head); c->head = NULL; struct page *p = calloc(1, sizeof *p); if (!p) return -1; p->number = number; c->head = p; *out = p; return 0; }
static int some(struct cache *c, int number, struct page **out) { free(c->head); c->head = NULL; struct page *p = calloc(1, sizeof *p); if (!p) return -1; p->number = number; c->head = p; if (number > 3) *out = p; return 0; }
static void quiet(struct cache *c, int number, struct page **out) { free(c->head); c->head = NULL; struct page *p = calloc(1, sizeof *p); if (!p) return; p->number = number; c->head = p; *out = p; }
int a1(struct cache *c, int n) { struct page *p = c->head; if (!p || p->number != n) if (add(c, n, &p) != 0) return -1; return ++p->hits; }
int a2(struct cache *c, int n) { struct page *p = c->head; if (!p || p->number != n) { int rc = add(c, n, &p); if (rc) return rc; } return ++p->hits; }
// expected-error@+1 {{'p' was taken from 'c' before the call to 'some', which may release or replace what 'c' owns [weavec-safe:stale-borrow]}}
int b1(struct cache *c, int n) { struct page *p = c->head; if (!p || p->number != n) if (some(c, n, &p) != 0) return -1; return ++p->hits; }
// expected-error@+1 {{'p' was taken from 'c' before the call to 'quiet', which may release or replace what 'c' owns [weavec-safe:stale-borrow]}}
int b2(struct cache *c, int n) { struct page *p = c->head; if (!p || p->number != n) quiet(c, n, &p); return p ? ++p->hits : 0; }
// expected-error@+1 {{'p' was taken from 'c' before the call to 'add', which may release or replace what 'c' owns [weavec-safe:stale-borrow]}}
int b3(struct cache *c, int n) { struct page *p = c->head; if (!p || p->number != n) (void)add(c, n, &p); return p ? ++p->hits : 0; }
// expected-error@+1 {{'p' was taken from 'c' before the call to 'add', which may release or replace what 'c' owns [weavec-safe:stale-borrow]}}
int b4(struct cache *c, int n) { struct page *p = c->head; if (!p) return 0; if (add(c, n, &p) != 0) return p->hits; return ++p->hits; }
// expected-error@+2 {{'p' was taken from 'c' before the call to 'put', which may release or replace what 'c' owns [weavec-safe:stale-borrow]}}
// expected-error@+1 {{'p' was taken from 'c' before the call to 'put', which may release or replace what 'c' owns [weavec-safe:stale-borrow]}}
int b5(struct cache *c, int n) { struct page *p = c->head; if (!p) return 0; if (put(c, n, &p) != 0) return p->hits; return ++p->hits; }
// expected-error@+1 {{'p' was taken from 'c' before the call to 'put', which may release or replace what 'c' owns [weavec-safe:stale-borrow]}}
int b6(struct cache *c, int n) { struct page *p = c->head; if (!p) return 0; put(c, n, &p); return ++p->hits; }
// expected-error@+1 {{'q' was taken from 'c' before the call to 'add', which may release or replace what 'c' owns [weavec-safe:stale-borrow]}}
int b7(struct cache *c, int n) { struct page *p; if (add(c, n, &p)) return 0; struct page *q = p; if (add(c, n + 1, &p)) return 0; return q->hits + p->hits; }
int a3(struct cache *c, int n) { struct page *p; if (add(c, n, &p)) return 0; int h = p->hits; if (add(c, n + 1, &p)) return 0; return h + p->hits; }
int a4(struct cache *c, int n) { struct page *p; if (put(c, n, &p)) return 0; int h = p->hits; if (put(c, n + 1, &p)) return 0; return h + p->hits; }
