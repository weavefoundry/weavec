// RFC 0043 amendment 231: a pointer to a node that a function of the file then
// links into a list, or into a tree: it points to where the node is now, unless
// the function may have released it.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
typedef struct Inode {
  char *WEAVEC_OWNED name;
  struct Inode *WEAVEC_OWNED next;
  struct Inode *WEAVEC_OWNED children;
  int v;
} Inode;
Inode *WEAVEC_OWNED inode_new(int v);
void inode_free(Inode *WEAVEC_OWNED n);
static void push(Inode *dir, Inode *WEAVEC_OWNED child) {
  child->next = dir->children;
  dir->children = child;
}
static void sorted(Inode *dir, Inode *WEAVEC_OWNED child) {
  Inode **pp = &dir->children;
  while (*pp != NULL && (*pp)->v < child->v)
    pp = &(*pp)->next;
  child->next = *pp;
  *pp = child;
}
static void last(Inode *dir, Inode *WEAVEC_OWNED child) {
  if (!dir->children) {
    dir->children = child;
    return;
  }
  Inode *t = dir->children;
  while (t->next)
    t = t->next;
  t->next = child;
}
static void trim(Inode *dir, Inode *WEAVEC_OWNED child) {
  inode_free(child->children);
  child->children = NULL;
  child->next = dir->children;
  dir->children = child;
}
static int maybe(Inode *dir, Inode *WEAVEC_OWNED child) {
  if (dir->v > 3) {
    inode_free(child);
    return -1;
  }
  child->next = dir->children;
  dir->children = child;
  return 0;
}
static void only(Inode *dir, Inode *WEAVEC_OWNED child) {
  inode_free(dir->children);
  dir->children = child;
}
static void drop1(Inode *dir, Inode *WEAVEC_OWNED child) {
  child->next = NULL;
  Inode *old = dir->children;
  dir->children = child;
  inode_free(old);
}
int a1(Inode *d) {
  Inode *m = inode_new(1);
  if (!m)
    return 0;
  push(d, m);
  return m->v;
}
int a2(Inode *d) {
  Inode *m = inode_new(1);
  if (!m)
    return 0;
  sorted(d, m);
  return m->v;
}
int a3(Inode *d) {
  Inode *m = inode_new(1);
  if (!m)
    return 0;
  last(d, m);
  return m->v;
}
int b1(Inode *d) {
  Inode *m = inode_new(1);
  if (!m)
    return 0;
  Inode *k = m;
  push(d, m);
  return k->v;
}
int b2(Inode *d) {
  Inode *m = inode_new(1);
  if (!m)
    return 0;
  Inode *k = m;
  sorted(d, m);
  return k->v;
}
int b3(Inode *d) {
  Inode *m = inode_new(1);
  if (!m)
    return 0;
  Inode *k = m;
  last(d, m);
  return k->v;
}
int b4(Inode *d, int c) {
  Inode *k = NULL;
  if (c) {
    Inode *m = inode_new(1);
    if (!m)
      return 0;
    k = m;
    push(d, m);
  }
  return k ? k->v : 0;
}
int b5(Inode *d, int c) {
  Inode *k = d->children;
  if (!k) {
    Inode *m = inode_new(1);
    if (!m)
      return 0;
    k = m;
    sorted(d, m);
  }
  return k->v;
}
int b6(Inode *d, int c) {
  Inode *at = d;
  while (c--) {
    Inode *k = at->children;
    if (!k) {
      Inode *m = inode_new(1);
      if (!m)
        return 0;
      k = m;
      push(at, m);
    }
    at = k;
  }
  return at->v;
}
int b7(Inode *d, int c) {
  Inode *at = d;
  while (c--) {
    Inode *k = at->children;
    if (!k) {
      Inode *m = inode_new(1);
      if (!m)
        return 0;
      push(at, m);
      k = m;
    }
    at = k;
  }
  return at->v;
}
int x1(Inode *d) {
  Inode *m = inode_new(1);
  if (!m)
    return 0;
  Inode *k = m;
  push(d, m);
  inode_free(d->children);
  d->children = NULL;
// expected-error@+1 {{'k' points into what 'd->children' owned before it was moved to 'inode_free' [weavec-safe:stale-borrow]}}
  return k->v;
}
int x2(Inode *d) {
  Inode *m = inode_new(1);
  if (!m)
    return 0;
  Inode *k = m;
  maybe(d, m);
// expected-error@+1 {{'k' points into what 'm' owned before it was moved to 'maybe' [weavec-safe:stale-borrow]}}
  return k->v;
}
int x3(Inode *d) {
  Inode *m = inode_new(1);
  if (!m)
    return 0;
  Inode *k = m->children;
  trim(d, m);
// expected-error@+1 {{'k' points into what 'm' owned before it was moved to 'trim' [weavec-safe:stale-borrow]}}
  return k ? k->v : 0;
}
int x4(Inode *d) {
  Inode *m = inode_new(1);
  if (!m)
    return 0;
  Inode *k = m;
  inode_free(m);
// expected-error@+1 {{'k' points into what 'm' owned before it was moved to 'inode_free' [weavec-safe:stale-borrow]}}
  return k->v;
}
int x5(Inode *d) {
  Inode *m = inode_new(1);
  if (!m)
    return 0;
  int *k = &m->v;
  push(d, m);
  return *k;
}
int x6(Inode *d) {
  Inode *m = inode_new(1);
  if (!m)
    return 0;
  char *k = m->name;
  push(d, m);
  return k ? *k : 0;
}
int x7(Inode *d) {
  Inode *m = inode_new(1);
  if (!m)
    return 0;
  Inode *k = m;
  if (maybe(d, m) != 0)
    return -1;
  return k->v;
}
int x8(Inode *d) {
  Inode *m = inode_new(1);
  if (!m)
    return 0;
  Inode *k = m;
  if (maybe(d, m) != 0)
// expected-error@+1 {{'k' points into what 'm' owned before it was moved to 'maybe' [weavec-safe:stale-borrow]}}
    return k->v;
  return k->v;
}
int x9(Inode *d) {
  Inode *m = inode_new(1);
  if (!m)
    return 0;
  Inode *k = d->children;
  only(d, m);
// expected-error@+1 {{'k' was taken from 'd' before the call to 'only', which may release or replace what 'd' owns [weavec-safe:stale-borrow]}}
  return k ? k->v : 0;
}
int y1(Inode *d, int c) {
  Inode *m = inode_new(1);
  if (!m)
    return 0;
  Inode *k = c ? d->children : m;
  only(d, m);
// expected-error@+1 {{'k' was taken from 'd' before the call to 'only', which may release or replace what 'd' owns [weavec-safe:stale-borrow]}}
  return k ? k->v : 0;
}
int y2(Inode *d, int c) {
  Inode *m = inode_new(1);
  if (!m)
    return 0;
  Inode *k = m;
  if (c)
    k = d->children;
  drop1(d, m);
// expected-error@+1 {{'k' was taken from 'd' before the call to 'drop1', which may release or replace what 'd' owns [weavec-safe:stale-borrow]}}
  return k ? k->v : 0;
}
int y3(Inode *d) {
  Inode *m = inode_new(1);
  if (!m)
    return 0;
  Inode *k = m;
  only(d, m);
  return k->v;
}
int y4(Inode *d, int c) {
  Inode *k = NULL;
  for (int i = 0; i < c; i++) {
    Inode *m = inode_new(1);
    if (!m)
      return 0;
    if (!k)
      k = m;
    only(d, m);
  }
// expected-error@+1 {{'k' was taken from 'd' before the call to 'only', which may release or replace what 'd' owns [weavec-safe:stale-borrow]}}
  return k ? k->v : 0;
}
int y5(Inode *d, int c) {
  Inode *k = NULL;
  for (int i = 0; i < c; i++) {
    Inode *m = inode_new(1);
    if (!m)
      return 0;
    if (!k)
      k = m;
    push(d, m);
  }
  return k ? k->v : 0;
}
int y6(Inode *d) {
  Inode *m = inode_new(1);
  if (!m)
    return 0;
  Inode *k = m;
  push(d, m);
// expected-error@+1 {{'d->children' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  d->children = NULL;
// expected-error@+1 {{'k' points into what 'd->children' owned before it was replaced [weavec-safe:stale-borrow]}}
  return k->v;
}
int y7(Inode *d) {
  Inode *m = inode_new(1);
  if (!m)
    return 0;
  Inode *k = m;
  Inode *n = m;
  push(d, n);
  return k->v + m->v;
}
int z1(Inode *d, int c) {
  Inode *k = NULL;
  for (int i = 0; i < c; i++) {
    Inode *m = inode_new(1);
    if (!m)
      return 0;
    k = m;
    push(d, m);
  }
  return k ? k->v : 0;
}
int z2(Inode *d, int c) {
  Inode *k = NULL;
  {
    Inode *m = inode_new(1);
    if (!m)
      return 0;
    if (!k)
      k = m;
    push(d, m);
  }
  return k ? k->v : 0;
}
int z3(Inode *d, int c) {
  Inode *k = d->children;
  {
    Inode *m = inode_new(1);
    if (!m)
      return 0;
    if (!k)
      k = m;
    push(d, m);
  }
  return k ? k->v : 0;
}
int z4(Inode *d, int c) {
  Inode *k = NULL;
  for (int i = 0; i < c; i++) {
    Inode *m = inode_new(1);
    if (!m)
      return 0;
    if (!k)
      k = m;
    m->next = d->children;
    d->children = m;
  }
  return k ? k->v : 0;
}
int w1(Inode *d, int c) {
  Inode *k = d->children;
  if (k && c)
    k = k->next;
  Inode *m = inode_new(1);
  if (!m)
    return 0;
  push(d, m);
  return k ? k->v : 0;
}
int w2(Inode *d, int c) {
  Inode *k = d->children;
  if (k && c)
    k = k->next;
  Inode *m = inode_new(1);
  if (!m)
    return 0;
  only(d, m);
// expected-error@+1 {{'k' was taken from 'd' before the call to 'only', which may release or replace what 'd' owns [weavec-safe:stale-borrow]}}
  return k ? k->v : 0;
}
int w3(Inode *d, int c) {
  Inode *k = d->children;
  if (k && c)
    k = k->next;
  Inode *m = inode_new(1);
  if (!m)
    return 0;
  push(d, m);
  inode_free(d->children);
  d->children = NULL;
// expected-error@+1 {{'k' points into what 'd->children' owned before it was moved to 'inode_free' [weavec-safe:stale-borrow]}}
  return k ? k->v : 0;
}
static void two(Inode *d, Inode *e, Inode *WEAVEC_OWNED m) {
  e->children = m->children;
  m->children = NULL;
  m->next = NULL;
  d->children = m;
}
int w4(Inode *d, Inode *e, int c) {
  Inode *m = inode_new(1);
  if (!m)
    return 0;
  Inode *k = m->children;
  two(d, e, m);
  inode_free(e->children);
  e->children = NULL;
// expected-error@+1 {{'k' points into what 'm' owned before it was moved to 'two' [weavec-safe:stale-borrow]}}
  return k ? k->v : 0;
}
