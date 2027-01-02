// RFC 0043, amendment 255: what a member of a local struct leads to is
// changed by a call that is given the member, or the struct.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
struct buf {
  char *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) data;
  size_t cap;
};
struct scan {
  struct buf *WEAVEC_BORROWED text;
  char *WEAVEC_BORROWED at;
};
struct ctx {
  struct buf *WEAVEC_BORROWED text;
  int n;
};
void clear(struct buf *t);
char a(struct buf *t) {
  if (t->cap == 0)
    return 0;
  char *at = t->data;
  struct buf *u = t;
  clear(u);
// expected-error@+1 {{'at' was taken from 't' before the call to 'clear', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
  return *at;
}
char b(struct buf *t) {
  if (t->cap == 0)
    return 0;
  char *at = t->data;
  struct ctx u = {t, 0};
  clear(u.text);
// expected-error@+1 {{'at' was taken from 'u.text' before the call to 'clear', which may release or replace what 'u.text' owns [weavec-safe:stale-borrow]}}
  return *at;
}
char c(struct buf *t) {
  if (t->cap == 0)
    return 0;
  char *at = t->data;
  struct ctx u;
  u.text = t;
  clear(u.text);
// expected-error@+1 {{'at' was taken from 'u.text' before the call to 'clear', which may release or replace what 'u.text' owns [weavec-safe:stale-borrow]}}
  return *at;
}
char d(struct buf *t) {
  if (t->cap == 0)
    return 0;
  struct ctx u = {t, 0};
  char *at = u.text->data;
  clear(t);
// expected-error@+1 {{'at' was taken from 't' before the call to 'clear', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
  return *at;
}
char e(struct buf *t) {
  if (t->cap == 0)
    return 0;
  struct ctx u = {t, 0};
  char *at = u.text->data;
  clear(u.text);
// expected-error@+1 {{'at' was taken from 'u.text' before the call to 'clear', which may release or replace what 'u.text' owns [weavec-safe:stale-borrow]}}
  return *at;
}
char f(struct buf *t) {
  if (t->cap == 0)
    return 0;
  struct scan s = {t, t->data};
  clear(s.text);
// expected-error@+1 {{'s.at' was taken from 's.text' before the call to 'clear', which may release or replace what 's.text' owns [weavec-safe:stale-borrow]}}
  return *s.at;
}
char g(struct buf *t) {
  if (t->cap == 0)
    return 0;
  struct scan s = {t, t->data};
  free(s.text->data);
  s.text->data = NULL;
  s.text->cap = 0;
// expected-error@+1 {{'s.at' points into what 's.text->data' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  return *s.at;
}
void run(struct ctx *c);
char h(struct buf *t) {
  if (t->cap == 0)
    return 0;
  char *at = t->data;
  struct ctx u = {t, 0};
  run(&u);
// expected-error@+1 {{'at' was taken from 't' before the call to 'run', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
  return *at;
}
char i(struct buf *t, struct buf *o) {
  if (t->cap == 0)
    return 0;
  char *at = t->data;
  struct ctx u = {o, 0};
  run(&u);
  return *at;
} // one
char j(struct buf *t, struct buf *o) {
  if (t->cap == 0)
    return 0;
  char *at = t->data;
  struct ctx u = {o, 0};
  clear(u.text);
  return *at;
} // one
char k(struct buf *t) {
  if (t->cap == 0)
    return 0;
  struct ctx u = {t, 0};
  struct ctx *p = &u;
  char *at = t->data;
  clear(p->text);
// expected-error@+1 {{'at' was taken from 'u.text' before the call to 'clear', which may release or replace what 'u.text' owns [weavec-safe:stale-borrow]}}
  return *at;
}
struct rctx {
  const struct buf *WEAVEC_BORROWED text;
  int n;
};
static void run2(struct ctx *c) {
  free(c->text->data);
  c->text->data = NULL;
  c->text->cap = 0;
}
static void look(struct ctx *c) { c->n += (int)c->text->cap; }
static void byval(struct ctx c) {
  free(c.text->data);
  c.text->data = NULL;
  c.text->cap = 0;
}
static void grow(struct ctx *c) { run2(c); }
static void deep(struct ctx *c) {
  struct buf *b = c->text;
  free(b->data);
  b->data = NULL;
  b->cap = 0;
}
void other2(struct ctx *c);
void otherv(struct ctx c);
void read1(const struct ctx *c);
void read2(struct rctx *c);
char a2(struct buf *t) {
  if (t->cap == 0)
    return 0;
  char *at = t->data;
  struct ctx u = {t, 0};
  run2(&u);
// expected-error@+1 {{'at' was taken from 't' before the call to 'run2', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
  return *at;
}
char b2(struct buf *t) {
  if (t->cap == 0)
    return 0;
  char *at = t->data;
  struct ctx u = {t, 0};
  look(&u);
  return *at;
} // one
char c2(struct buf *t) {
  if (t->cap == 0)
    return 0;
  char *at = t->data;
  struct ctx u = {t, 0};
  byval(u);
// expected-error@+1 {{'at' was taken from 't' before the call to 'byval', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
  return *at;
}
char d2(struct buf *t) {
  if (t->cap == 0)
    return 0;
  char *at = t->data;
  struct ctx u = {t, 0};
  grow(&u);
// expected-error@+1 {{'at' was taken from 't' before the call to 'grow', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
  return *at;
}
char e2(struct buf *t) {
  if (t->cap == 0)
    return 0;
  char *at = t->data;
  struct ctx u = {t, 0};
  deep(&u);
// expected-error@+1 {{'at' was taken from 't' before the call to 'deep', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
  return *at;
}
char f2(struct buf *t) {
  if (t->cap == 0)
    return 0;
  char *at = t->data;
  struct ctx u = {t, 0};
  other2(&u);
// expected-error@+1 {{'at' was taken from 't' before the call to 'other2', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
  return *at;
}
char g2(struct buf *t) {
  if (t->cap == 0)
    return 0;
  char *at = t->data;
  struct ctx u = {t, 0};
  otherv(u);
// expected-error@+1 {{'at' was taken from 't' before the call to 'otherv', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
  return *at;
}
char h2(struct buf *t) {
  if (t->cap == 0)
    return 0;
  char *at = t->data;
  struct ctx u = {t, 0};
  read1(&u);
  return *at;
}
char i2(struct buf *t) {
  if (t->cap == 0)
    return 0;
  char *at = t->data;
  struct rctx u = {t, 0};
  read2(&u);
  return *at;
} // one
char j2(struct buf *t) {
  if (t->cap == 0)
    return 0;
  struct ctx u = {t, 0};
  run2(&u);
  if (t->cap == 0)
    return 0;
  char *at = t->data;
  return *at;
} // one
void k2(struct buf *t) {
  struct ctx u = {t, 0};
  for (int n = 0; n < 3; n++) {
    run2(&u);
    if (t->cap) {
      char *at = t->data;
      *at = 1;
    }
  }
} // one
char l2(void) {
  struct buf t = {malloc(3), 3};
  if (!t.data)
    return 0;
  char *at = t.data;
  *at = 1;
  struct ctx u = {&t, 0};
  run2(&u);
// expected-error@+1 {{'at' was taken from 't' before the call to 'run2', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
  char r = *at;
  free(t.data);
  return r;
}
char m2(void) {
  struct buf t = {malloc(3), 3};
  if (!t.data)
    return 0;
  char *at = t.data;
  *at = 1;
  struct ctx u = {&t, 0};
  free(u.text->data);
  u.text->data = NULL;
  u.text->cap = 0;
// expected-error@+2 {{'at' points into what 'u.text->data' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
// expected-error@+1 {{returning while 't.data' may still own its block [weavec-safe:owner-leak]}}
  return *at;
}
struct vec {
  int *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) at;
  int n;
  struct buf name;
};
struct vc {
  struct vec *WEAVEC_BORROWED v;
  struct buf *WEAVEC_BORROWED b;
};
void push(struct vc *c, int x);
int n2(struct vec *v, struct buf *b) {
  struct vc c = {v, b};
  struct buf *name = &v->name;
  push(&c, 1);
  return (int)name->cap;
} // one
int o2(struct vec *v, struct buf *b, struct vec *w) {
  if (w->n == 0)
    return 0;
  struct vc c = {v, b};
  int *p = w->at;
  push(&c, 1);
  return *p;
} // one
int p2(struct vec *v, struct buf *b) {
  if (v->n == 0)
    return 0;
  struct vc c = {v, b};
  int *p = v->at;
  push(&c, 1);
// expected-error@+1 {{'p' was taken from 'v' before the call to 'push', which may release or replace what 'v' owns [weavec-safe:stale-borrow]}}
  return *p;
}
int q2(struct vec *v, struct buf *b) {
  struct vc c = {v, b};
  int s = 0;
  for (int i = 0; i < v->n; i++) {
    push(&c, 1);
    if (i < v->n)
      s += v->at[i];
  }
  return s;
} // one
