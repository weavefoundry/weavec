// RFC 0041, amendment 45: what a function returns out of a block that its
// parameter's object owns is stored as a reference, whatever its parameter
// says.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
struct block {
  struct block *WEAVEC_OWNED next;
  size_t used, cap;
  char *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) mem;
};
struct pool {
  struct block *WEAVEC_OWNED head;
  char small[16];
  char *WEAVEC_BORROWED WEAVEC_COUNTED_BY(lent) other;
  size_t lent;
};
static char *WEAVEC_COUNTED_BY(n)
    take(struct pool *p WEAVEC_LIFETIMEBOUND, size_t n) {
  char *at = p->head->mem + p->head->used;
  p->head->used += n;
  return at;
}
static char *WEAVEC_COUNTED_BY(3) inside(struct pool *p WEAVEC_LIFETIMEBOUND) {
  return p->small;
}
static char *WEAVEC_COUNTED_BY(1)
    either(struct pool *p WEAVEC_LIFETIMEBOUND, int c) {
  return c ? p->small : p->head->mem;
}
static char *WEAVEC_COUNTED_BY(1) lent(struct pool *p WEAVEC_LIFETIMEBOUND) {
  return p->other;
}
static char *WEAVEC_COUNTED_BY(n)
    twice(struct pool *p WEAVEC_LIFETIMEBOUND, size_t n) {
  return take(p, n);
}
char *WEAVEC_COUNTED_BY(3) elsewhere(struct pool *p WEAVEC_LIFETIMEBOUND);
struct entry {
  const char *text;
  size_t len;
};
struct counter {
  struct pool pool;
  struct entry e[4];
  struct entry *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) at;
  size_t n, cap;
};
static const char *kept;
void a(struct counter *c) { c->e[0].text = take(&c->pool, 3); } // one
void b(struct counter *c) {
  char *p = take(&c->pool, 3);
  c->at[c->n++] = (struct entry){p, 3};
} // one
// expected-error@+1 {{'c' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
void d(struct counter *c) { c->e[0].text = inside(&c->pool); }
// expected-error@+1 {{'c' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
void e(struct counter *c) { c->e[0].text = either(&c->pool, 1); }
// expected-error@+1 {{'c' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
void f(struct counter *c) { c->e[0].text = lent(&c->pool); }
void g(void *ctx) {
  struct counter *c = ctx;
  c->at[c->n++] = (struct entry){twice(&c->pool, 3), 3};
} // one
// expected-error@+1 {{'c' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
void h(struct counter *c) { c->e[0].text = elsewhere(&c->pool); }
void i(struct pool *p) { kept = take(p, 3); } // one
static void pool_free(struct pool *p) {
  while (p->head) {
    struct block *b = p->head;
    p->head = b->next;
    free(b->mem);
    free(b);
  }
}
char j(struct pool *p) {
  char *at = take(p, 3);
  pool_free(p);
// expected-error@+1 {{'at' was taken from 'p' before the call to 'pool_free', which may release or replace what 'p' owns [weavec-safe:stale-borrow]}}
  return *at;
}
char *k(void) {
  struct pool p = {0};
  char *at = take(&p, 3);
  pool_free(&p);
// expected-error@+2 {{the address of local 'p' cannot be returned: it is gone when 'k' returns [weavec-safe:escape]}}
// expected-error@+1 {{'at' was taken from 'p' before the call to 'pool_free', which may release or replace what 'p' owns [weavec-safe:stale-borrow]}}
  return at;
}
