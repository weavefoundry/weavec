// RFC 0043 amendment 330: a struct that is copied, and given owners of its
// own.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct item {
  int a, b;
  char *WEAVEC_OWNED name;
  struct item *WEAVEC_OWNED next;
};
struct pair {
  struct item in;
  int n;
  char *WEAVEC_OWNED more;
};

// The usual copies.
struct item *WEAVEC_OWNED copy_list(const struct item *r) {
  if (!r)
    return NULL;
  struct item *n = malloc(sizeof *n);
  if (!n)
    return NULL;
  *n = *r;
  n->name = strdup(r->name ? r->name : "");
  if (!n->name) {
    free(n);
    return NULL;
  }
  n->next = copy_list(r->next);
  return n;
}
struct item *WEAVEC_OWNED copy_one(struct item *r) {
  struct item *n = malloc(sizeof *n);
  if (!n)
    return NULL;
  *n = *r;
  n->next = NULL;
  if (n->name)
    n->name = strdup(n->name);
  return n;
}
struct item *WEAVEC_OWNED copy_choice(struct item *r) {
  struct item *n = malloc(sizeof *n);
  if (!n)
    return NULL;
  *n = *r;
  n->next = NULL;
  n->name = n->name ? strdup(n->name) : NULL;
  return n;
}
void copy_into(struct item *to, const struct item *from) {
  free(to->name);
  to->name = NULL;
  *to = *from;
  to->name = from->name ? strdup(from->name) : NULL;
  to->next = copy_list(from->next);
}
int only_reads(const struct pair *p, const struct item *list, int i, int n) {
  struct pair c = *p;
  c.in.a++;
  c.n += c.in.a;
  if (i < 0 || i >= n)
    return c.n;
  const struct item one = list[i];
  return c.n + one.a + one.b;
}
void emptied(struct item *r) {
  struct item n = *r;
  n.name = NULL;
  n.next = NULL;
  free(r->name);
  r->name = NULL;
  n.a++;
}

// Uses of what is only a copy.
struct item *WEAVEC_OWNED shared_name(const struct item *r) {
  struct item *n = malloc(sizeof *n);
  if (!n)
    return NULL;
  *n = *r;
  n->next = NULL;
// expected-error@+1 {{'n' is returned while 'n->name' is only a copy of 'r->name', which owns the block [weavec-safe:owner-moved]}}
  return n;
}
int reads(const struct item *r) {
  struct item n = *r;
// expected-error@+1 {{'n.name' is only a copy of 'r->name', which owns the block [weavec-safe:owner-moved]}}
  return puts(n.name);
}
char *WEAVEC_OWNED returns(const struct pair *p) {
  struct pair c = *p;
// expected-error@+1 {{'c.in.name' is only a copy of 'p->in.name', which owns the block [weavec-safe:owner-moved]}}
  return c.in.name;
}
void releases(const struct item *r) {
  struct item n = *r;
// expected-error@+1 {{'n.name' is only a copy of 'r->name', which owns the block [weavec-safe:owner-moved]}}
  free(n.name);
}
struct item by_value(const struct item *r) {
  struct item n = *r;
  n.next = NULL;
// expected-error@+1 {{'n' is copied while 'n.name' is only a copy of 'r->name', which owns the block [weavec-safe:owner-moved]}}
  return n;
}
struct item *WEAVEC_OWNED released_between(struct item *r) {
  struct item *n = malloc(sizeof *n);
  if (!n)
    return NULL;
  *n = *r;
  n->next = NULL;
  free(r->name);
  r->name = NULL;
// expected-error@+1 {{'n->name' is only a copy of 'r->name', which owns the block [weavec-safe:owner-moved]}}
  n->name = strdup(n->name);
  return n;
}
// Without owners of its own, the struct still moves.
struct item *WEAVEC_OWNED moved(struct item *r) {
  struct item *n = malloc(sizeof *n);
  if (!n)
    return NULL;
  *n = *r;
// expected-error@+2 {{'r->name' is left moved when 'moved' returns [weavec-safe:owner-moved]}}
// expected-error@+1 {{'r->next' is left moved when 'moved' returns [weavec-safe:owner-moved]}}
  return n;
}
void swapped(struct item *a, struct item *b) {
  struct item t = *a;
  *a = *b;
  *b = t;
}
void as_bytes(struct item *to, const struct item *from) {
// expected-error@+1 {{copying 'struct item' as bytes would leave two owners of its blocks [weavec-safe:owner-source]}}
  memcpy(to, from, sizeof *to);
// expected-error@+1 {{'to->name' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  to->name = NULL;
  to->next = NULL;
}

enum { NUMBER, TEXT, LIST };
struct value {
  int tag;
  union {
    char *WEAVEC_OWNED text WEAVEC_WHEN(TEXT);
    struct value *WEAVEC_OWNED list WEAVEC_WHEN(LIST);
    long number WEAVEC_WHEN(NUMBER);
  } u WEAVEC_TAGGED_BY(tag);
};
struct value *WEAVEC_OWNED copy_values(const struct value *v);

// A tagged union: the tests of either tag say which owner there is to assign.
struct value copy_value(const struct value *v) {
  struct value c = *v;
  switch (v->tag) {
  case TEXT:
    c.u.text = v->u.text ? strdup(v->u.text) : NULL;
    break;
  case LIST:
    c.u.list = copy_values(v->u.list);
    break;
  default:
    break;
  }
  return c;
}
struct value copy_tested(const struct value *v) {
  struct value c = *v;
  if (c.tag == TEXT)
    c.u.text = strdup(c.u.text);
  else if (c.tag == LIST)
    c.u.list = copy_values(v->u.list);
  return c;
}
struct value forgets_lists(const struct value *v) {
  struct value c = *v;
  if (v->tag == TEXT)
    c.u.text = strdup(v->u.text);
// expected-error@+1 {{'c' is copied while 'c.u.list' is only a copy of 'v->u.list', which owns the block [weavec-safe:owner-moved]}}
  return c;
}
struct value another_tag(const struct value *v, struct value *w) {
  struct value c = *v;
  w->tag = NUMBER;
  if (v->tag == NUMBER)
// expected-error@+1 {{'c' is copied while 'c.u.text' is only a copy of 'v->u.text', which owns the block [weavec-safe:owner-moved]}}
    return c;
  abort();
}

// Elements of an array that no name follows.
struct items {
  struct item *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) at;
  int n;
};
struct items copy_items(const struct items *v) {
  struct items c = *v;
  c.at = calloc(v->n ? v->n : 1, sizeof *c.at);
  if (!c.at) {
    c.n = 0;
    return c;
  }
  for (int i = 0; i < v->n; i++) {
    c.at[i] = v->at[i];
    c.at[i].name = strdup(c.at[i].name ? c.at[i].name : "");
    c.at[i].next = copy_list(v->at[i].next);
  }
  return c;
}
int first_element(struct items *v, const struct item *one) {
  if (!v->n)
    return 0;
// expected-error@+1 {{'*one' is reached through a pointer to const ('one') and cannot be moved or released [weavec-safe:owner-path]}}
  v->at[0] = *one;
  v->at[0].name = NULL;
  return 1;
}
typedef struct rec {
  int a;
  char *WEAVEC_OWNED name;
  char *WEAVEC_OWNED more;
} rec;
void tested1(rec *to, const rec *from) {
  *to = *from;
  if (from->name)
    to->name = strdup(from->name);
  to->more = from->more ? strdup(from->more) : NULL;
}
rec tested2(const rec *from) {
  rec r = *from;
  if (from->name)
    r.name = strdup(from->name);
  if (from->more)
    r.more = strdup(from->more);
  return r;
}
rec tested3(const rec *from) {
  rec r = *from;
  if (!from->name)
    r.more = NULL;
// expected-error@+1 {{'r' is copied while 'r.name' is only a copy of 'from->name', which owns the block [weavec-safe:owner-moved]}}
  return r;
}
rec tested4(rec *from) {
  rec r = *from;
  free(from->name);
  from->name = NULL;
  if (from->name)
    r.name = strdup(from->name);
  r.more = NULL;
// expected-error@+1 {{'r' is copied while 'r.name' is only a copy of 'from->name', which owns the block [weavec-safe:owner-moved]}}
  return r;
}
rec tested5(const rec *from) {
  rec r = *from;
  if (from->name != NULL) {
    r.name = strdup(from->name);
    if (!r.name)
      abort();
  }
  r.more = NULL;
  return r;
}
rec tested6(rec from, int cap) {
  rec v = from;
  if (v.name == NULL)
    v.name = calloc(cap, 1);
  return v;
}
rec *WEAVEC_OWNED tested7(rec *from) {
  rec *r = malloc(sizeof *r);
  if (!r)
    return NULL;
  *r = *from;
  if (from->name)
    r->name = strdup(from->name);
  if (r->more != NULL)
    r->more = strdup(r->more);
  return r;
}
// expected-error@+2 {{'to->name' is only a copy of 'from->name', which owns the block, when 'tested8' returns [weavec-safe:owner-moved]}}
// expected-error@+1 {{'to->more' is only a copy of 'from->more', which owns the block, when 'tested8' returns [weavec-safe:owner-moved]}}
void tested8(rec *to, const rec *from) { *to = *from; }
