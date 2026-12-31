// RFC 0043 amendment 218: a pointer that may point to one of several places,
// each of which owns something, borrows from all of them. A block that one of
// them gives up ends what was read through it, and so does a change through it
// of what was read from one of them. The same holds for what a member of a
// local struct points to.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
struct section {
  char *WEAVEC_OWNED label;
  char *WEAVEC_OWNED name;
};
struct link {
  struct section *last;
  struct section *WEAVEC_OWNED own;
};
void f1(struct section *s, struct section *t) {
  struct section *u = s;
  if (t)
    u = t;
  const char *p = u->label;
  free(s->label);
  s->label = strdup("zz");
  if (p)
// expected-error@+1 {{'p' points into what 's->label' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
    puts(p);
}
void f2(struct section *s, struct link *l) {
  struct section *u = s;
  if (l->last)
    u = l->last;
  const char *p = u->label;
  free(s->label);
  s->label = strdup("zz");
  if (p)
// expected-error@+1 {{'p' points into what 's->label' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
    puts(p);
}
void f3(struct section *s, struct link *l) {
  struct section *t = l->last;
  struct section *u = s;
  if (t)
    u = t;
  const char *p = u->label;
  free(s->label);
  s->label = strdup("zz");
  if (p)
// expected-error@+1 {{'p' points into what 's->label' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
    puts(p);
}
void f4(struct section *s, struct link *l) {
  struct section *u = l->last ? l->last : s;
  const char *p = u->label;
  free(s->label);
  s->label = strdup("zz");
  if (p)
// expected-error@+1 {{'p' points into what 's->label' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
    puts(p);
}
void f5(struct section *s, struct link *l) {
  struct section *u = l->own ? l->own : s;
  const char *p = u->label;
  free(s->label);
  s->label = strdup("zz");
  if (p)
// expected-error@+1 {{'p' points into what 's->label' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
    puts(p);
}
void f6(struct section *s, struct link *l) {
  struct section *u = l->last;
  if (!u)
    u = s;
  const char *p = u->label;
  free(s->label);
  s->label = strdup("zz");
  if (p)
// expected-error@+1 {{'p' points into what 's->label' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
    puts(p);
}
void f7(struct section *s, struct link *l) {
  const char *p = s->label;
  if (l->last)
    p = l->last->label;
  free(s->label);
  s->label = strdup("zz");
  if (p)
// expected-error@+1 {{'p' points into what 's->label' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
    puts(p);
}

struct links {
  struct section *last;
  struct section *WEAVEC_OWNED own;
  struct section in[4];
};
void g1(struct section *s, struct section *t) {
  struct section *u = s;
  if (t)
    u = t;
  const char *p = s->label;
  free(u->label);
  u->label = strdup("zz");
  if (p)
// expected-error@+1 {{'p' points into what 'u->label' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
    puts(p);
}
void g2(struct section *s, struct section *t) {
  struct section *u = t ? t : s;
  const char *p = t ? t->label : NULL;
  free(u->label);
  u->label = strdup("zz");
  if (p)
// expected-error@+1 {{'p' points into what 'u->label' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
    puts(p);
}
void g3(struct links *l, int i) {
  struct section *u = &l->in[0];
  if (i)
    u = &l->in[1];
  const char *p = u->label;
  free(l->in[1].label);
  l->in[1].label = strdup("zz");
  if (p)
// expected-error@+1 {{'p' points into what 'l->in[...].label' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
    puts(p);
}
void g4(struct links *l, int i) {
  struct section *u = &l->in[0];
  if (i)
    u = &l->in[1];
  const char *p = l->in[0].label;
  free(u->label);
  u->label = strdup("zz");
  if (p)
// expected-error@+1 {{'p' points into what 'u->label' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
    puts(p);
}
void g5(struct section *s, struct section *t) {
  struct section *u = s;
  if (t)
    u = t;
  const char *p = u->label;
  free(s->name);
  s->name = strdup("zz");
  if (p)
    puts(p);
}
void g6(struct section *s, struct section *t) {
  struct section *u = s;
  if (t)
    u = t;
  const char *p = u->label;
  if (p)
    puts(p);
  free(s->label);
  s->label = NULL;
}
void g7(struct section *s, struct section *t) {
  struct section *u = s;
  if (t)
    u = t;
  const char *p = u->label;
  free(u->name);
  u->name = NULL;
  if (p)
    puts(p);
}
void g8(struct section *s, struct section *t) {
  struct section *u = s;
  if (t)
    u = t;
  const char *p = u->label;
  free(u->label);
  u->label = NULL;
  if (p)
// expected-error@+1 {{'p' points into what 'u->label' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
    puts(p);
}
void g9(struct section *s, struct section *t) {
  struct section a = {.label = strdup("a")}, *u = &a;
  if (t)
    u = t;
  const char *p = u->label;
  free(a.label);
  a.label = NULL;
  if (p)
// expected-error@+1 {{'p' points into what 'a.label' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
    puts(p);
  free(a.name);
  (void)s;
}
void g10(struct section *s, struct section *t, int n) {
  struct section *u = s;
  for (int i = 0; i < n; i++) {
    const char *p = u->label;
    free(s->label);
    s->label = strdup("q");
    if (p)
// expected-error@+1 {{'p' points into what 's->label' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
      puts(p);
    u = t;
  }
}
void g11(struct section *s, struct section *t, int n) {
  struct section *u = s;
  if (n)
    u = t;
  struct section *v = u;
  const char *p = v->label;
  free(s->label);
  s->label = strdup("q");
  if (p)
// expected-error@+1 {{'p' points into what 's->label' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
    puts(p);
}
static void use(struct section *u, struct section *s) {
  const char *p = u->label;
  free(s->label);
  s->label = NULL;
  if (p)
    puts(p);
}
void g12(struct section *s, struct section *t, int n) {
  struct section *u = s;
  if (n)
    u = t;
// expected-error@+1 {{'u' and 's' overlap, and 'use' may change owners through argument 2 [weavec-safe:call-alias]}}
  use(u, s);
}
void g13(struct section *s, struct section *t, int n) {
  struct section *u = s;
  if (n)
    u = t;
  free(s->label);
  s->label = NULL;
  if (u->label)
    puts(u->label);
}
void g14(struct section *s, struct section *t, int n) {
  struct section *u = s;
  if (n)
    u = t;
  char *q = u->label;
  u->label = NULL;
  if (s->label)
    puts(s->label);
  free(q);
}
void g15(struct section *s, struct section *t, int n) {
  struct section *u = s;
  if (n)
    u = t;
// expected-error@+1 {{'u->label' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  free(u->label);
  if (s->label)
    puts(s->label);
  u->label = NULL;
}

struct inner {
  char *WEAVEC_OWNED label;
  int n;
};
struct part {
  char *WEAVEC_OWNED label;
  char *WEAVEC_OWNED name;
  struct inner in;
  struct part *WEAVEC_OWNED next;
};
void h1(struct part *s, struct part *u, int c) {
  if (c)
    u = s;
  const char *p = u->label;
  free(s->label);
  s->label = strdup("zz");
  if (p)
// expected-error@+1 {{'p' points into what 's->label' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
    puts(p);
}
void h2(struct part *s, struct part *u, int c) {
  const char *p = u->label;
  if (c)
    u = s;
  free(u->label);
  u->label = strdup("zz");
  if (p)
// expected-error@+1 {{'p' points into what 'u->label' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
    puts(p);
}
void h3(struct part *s, struct part *t) {
  struct part *u = s;
  s = t;
  const char *p = u->label;
  free(s->label);
  s->label = strdup("zz");
  if (p)
    puts(p);
}
void h4(struct part *s, struct part *t) {
  struct part *u = s;
  s = t;
  const char *p = u->label;
  free(u->label);
  u->label = NULL;
  if (p)
// expected-error@+1 {{'p' points into what 'u->label' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
    puts(p);
}
void h5(struct part *s, struct part *t, int c) {
  struct part *u = s;
  if (c)
    u = t;
  struct inner *q = &u->in;
  const char *p = q->label;
  free(s->in.label);
  s->in.label = strdup("zz");
  if (p)
// expected-error@+1 {{'p' points into what 's->in.label' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
    puts(p);
}
void h7(struct part *s, struct part *t, int c) {
  struct part *u = s;
  if (c)
    u = t;
  const char *p = u->in.label;
  free(s->in.label);
  s->in.label = strdup("zz");
  if (p)
// expected-error@+1 {{'p' points into what 's->in.label' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
    puts(p);
}
void h8(struct part *s, struct part *t, int c) {
  struct part *u = s;
  if (c)
    u = t;
  const char *p = u->in.label;
  free(s->label);
  s->label = strdup("zz");
  if (p)
    puts(p);
}
void h9(struct part *s, struct part *t, int c) {
  struct part *u = s;
  if (c)
    u = t;
  for (; u; u = u->next) {
    const char *p = u->label;
    if (p)
      puts(p);
  }
  free(s->label);
  s->label = NULL;
}
static const char *labelOf(const struct part *u WEAVEC_LIFETIMEBOUND) {
  return u->label;
}
void h11(struct part *s, struct part *t, int c) {
  struct part *u = s;
  if (c)
    u = t;
  const char *p = labelOf(u);
  free(s->label);
  s->label = strdup("zz");
  if (p)
// expected-error@+1 {{'p' points into what 's->label' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
    puts(p);
}
void h12(struct part *s, struct part *t, int c) {
  struct part *u = s;
  if (c)
    u = t;
  struct part *v = c > 3 ? u : t;
  const char *p = v->label;
  free(s->label);
  s->label = strdup("zz");
  if (p)
// expected-error@+1 {{'p' points into what 's->label' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
    puts(p);
}
struct partref {
  const struct part *WEAVEC_BORROWED of;
  const char *WEAVEC_BORROWED text;
};
void h13(struct part *s, struct part *t, int c) {
  struct part *u = s;
  if (c)
    u = t;
  struct partref r = {u, u->label};
  free(s->label);
  s->label = strdup("zz");
// expected-error@+1 {{'r.text' points into what 's->label' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  if (r.text)
    puts(r.text);
}
void h14(struct part *s, struct part *t, int c) {
  struct part *u = s;
  if (c)
    u = t;
  struct partref r = {u, NULL};
  const char *p = r.of->label;
  free(s->label);
  s->label = strdup("zz");
  if (p)
// expected-error@+1 {{'p' points into what 's->label' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
    puts(p);
}

/* Through a member of a local struct. */
struct ref {
  const struct section *WEAVEC_BORROWED of;
  const char *WEAVEC_BORROWED text;
};
struct mref {
  struct section *WEAVEC_BORROWED of;
  int k;
};
void i1(struct section *s) {
  struct ref r = {s, NULL};
  const char *p = r.of->label;
  free(s->label);
  s->label = strdup("zz");
  if (p)
// expected-error@+1 {{'p' points into what 's->label' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
    puts(p);
}
void i2(struct section *s) {
  struct ref r;
  r.of = s;
  r.text = NULL;
  const char *p = r.of->label;
  free(s->label);
  s->label = strdup("zz");
  if (p)
// expected-error@+1 {{'p' points into what 's->label' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
    puts(p);
}
void i3(struct section *s) {
  struct mref r = {s, 0};
  const char *p = r.of->label;
  free(s->label);
  s->label = strdup("zz");
  if (p)
// expected-error@+1 {{'p' points into what 's->label' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
    puts(p);
}
void i4(struct section *s) {
  struct mref r = {s, 0};
  const char *p = s->label;
  free(r.of->label);
  r.of->label = strdup("zz");
  if (p)
// expected-error@+1 {{'p' points into what 'r.of->label' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
    puts(p);
}
void i5(struct section *s) {
  struct ref r = {s, NULL};
  const char *p = r.of->label;
  free(s->name);
  s->name = strdup("zz");
  if (p)
    puts(p);
}
void i6(struct section *s) {
  struct ref r = {s, NULL};
  struct ref *q = &r;
  const char *p = q->of->label;
  free(s->label);
  s->label = strdup("zz");
  if (p)
// expected-error@+1 {{'p' points into what 's->label' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
    puts(p);
}
static const char *label(const struct ref *r WEAVEC_LIFETIMEBOUND) {
  return r->of->label;
}
void i7(struct section *s) {
  struct ref r = {s, NULL};
  const char *p = label(&r);
  free(s->label);
  s->label = strdup("zz");
  if (p)
// expected-error@+1 {{'p' points into what 's->label' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
    puts(p);
}
void i8(struct section *s) {
  struct ref r = {s, s->label};
  r.text = r.of->label;
  free(s->label);
  s->label = strdup("zz");
// expected-error@+1 {{'r.text' points into what 's->label' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  if (r.text)
    puts(r.text);
}
void i9(struct section *s) {
  struct ref r = {s, NULL};
  const struct section *t = r.of;
  const char *p = t->label;
  free(s->label);
  s->label = strdup("zz");
  if (p)
// expected-error@+1 {{'p' points into what 's->label' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
    puts(p);
}
