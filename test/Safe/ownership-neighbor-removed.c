// A node stays in use while the next one is joined with it and taken out, or
// a new one is put after it (RFC 0043, amendment 356).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
struct run {
  struct run *prev, *WEAVEC_OWNED next;
  size_t len;
  char *WEAVEC_OWNED text;
};
struct line {
  struct run *WEAVEC_OWNED first, *last;
};
static void removed(struct line *l, struct run *r) {
  if (r->prev)
    r->prev->next = r->next;
  else
    l->first = r->next;
  if (r->next)
    r->next->prev = r->prev;
  else
    l->last = r->prev;
  free(r->text);
  free(r);
}
static void after(struct line *l, struct run *WEAVEC_ESCAPES at,
                  struct run *WEAVEC_OWNED r) {
  r->prev = at;
  r->next = at ? at->next : l->first;
  if (r->next)
    r->next->prev = r;
  else
    l->last = r;
  if (at)
    at->next = r;
  else
    l->first = r;
}
void merges(struct line *l) {
  for (struct run *r = l->first; r && r->next;) {
    struct run *n = r->next;
    if (n->len > 8) {
      r = n;
      continue;
    }
    char *text = realloc(r->text, r->len + n->len + 1);
    if (!text)
      return;
    memcpy(text + r->len, n->text, n->len + 1);
    r->text = text;
    r->len += n->len;
    removed(l, n);
  }
}
void skips(struct line *l) {
  for (struct run *r = l->first; r; r = r->next)
    while (r->next && r->next->len == 0)
      removed(l, r->next);
}
void splits(struct line *l, size_t at) {
  struct run *r = l->first;
  while (r && at >= r->len) {
    at -= r->len;
    r = r->next;
  }
  if (!r)
    return;
  struct run *rest = calloc(1, sizeof *rest);
  if (!rest)
    return;
  rest->len = r->len - at;
  after(l, r, rest);
  r->len = at;
}
/* The neighbor is not always the one that goes. */
static void removes_before(struct line *l, struct run *r) {
  struct run *p = r->prev;
  if (p)
    removed(l, p);
}
static void removes_some(struct line *l, struct run *r) {
  if (r->len)
    removed(l, r);
  else
    while (l->first)
      removed(l, l->first);
}
size_t gone_before(struct line *l) {
  struct run *r = l->first;
  if (!r || !r->next)
    return 0;
  struct run *n = r->next;
  removes_before(l, n);
// expected-error@+1 {{'r' was taken from 'l' before the call to 'removes_before', which may release or replace what 'l' owns [weavec-safe:stale-borrow]}}
  return r->len;
}
size_t gone_with_all(struct line *l) {
  struct run *r = l->first;
  if (!r || !r->next)
    return 0;
  struct run *n = r->next;
  removes_some(l, n);
// expected-error@+1 {{'r' was taken from 'l' before the call to 'removes_some', which may release or replace what 'l' owns [weavec-safe:stale-borrow]}}
  return r->len;
}
size_t gone_itself(struct line *l) {
  struct run *r = l->first;
  if (!r || !r->next)
    return 0;
  struct run *n = r->next;
  removed(l, r->next);
// expected-error@+1 {{'n' was taken from 'l' before the call to 'removed', which may release or replace what 'l' owns [weavec-safe:stale-borrow]}}
  return n->len;
}
size_t either(struct line *l, struct run *q) {
  struct run *r = l->first;
  if (!r || !r->next)
    return 0;
  struct run *n = r->next;
  if (q)
    n = q;
  removed(l, n);
// expected-error@+1 {{'r' was taken from 'l' before the call to 'removed', which may release or replace what 'l' owns [weavec-safe:stale-borrow]}}
  return r->len;
}
void grows_itself(struct line *l) {
  struct run *r = l->first;
  if (!r || !r->next)
    return;
  struct run *n = r->next;
  char *text = realloc(r->text, r->len + n->len + 1);
  if (!text)
    return;
  n = r;
// expected-error@+1 {{'n->text' is 'l->first->text', which was released by 'realloc' [weavec-safe:owner-moved]}}
  memcpy(text + r->len, n->text, n->len);
  r->text = text;
}
