// RFC 0043 amendment 261: a function that is given an object and a part of
// what it leads to: its body is asked whether that is right.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
typedef struct item {
  char *WEAVEC_OWNED text;
  int v;
  struct item *WEAVEC_OWNED next;
} item;
typedef struct ses {
  item *WEAVEC_OWNED first;
  int n;
  struct ses *WEAVEC_OWNED next;
} ses;
typedef struct bus {
  ses *WEAVEC_OWNED all;
  item *WEAVEC_OWNED spare;
  ses *cur;
  int n;
} bus;
static item *WEAVEC_OWNED make(const char *t) {
  item *i = calloc(1, sizeof *i);
  if (!i)
    abort();
  i->text = strdup(t);
  return i;
}
static ses *find(bus *b, int n) {
  for (ses *s = b->all; s; s = s->next)
    if (s->n == n)
      return s;
  return NULL;
}
static ses *put(bus *b, int n) {
  ses *s = find(b, n);
  if (s)
    return s;
  s = calloc(1, sizeof *s);
  if (!s)
    abort();
  s->n = n;
  s->next = b->all;
  b->all = s;
  return s;
}
static void drop1(ses *s) {
  item *i = s->first;
  if (i) {
    s->first = i->next;
    free(i->text);
    free(i);
  }
}
static void drops(bus *b) {
  ses *s = b->all;
  if (s) {
    b->all = s->next;
    while (s->first)
      drop1(s);
    free(s);
  }
}
static void clear(bus *b) {
  while (b->all)
    drops(b);
}
// fine whatever overlaps
static void f1(bus *b, ses *s) {
  drop1(s);
  b->n++;
}
static void f2(bus *b, ses *s) {
  item *i = make("x");
  i->next = s->first;
  s->first = i;
  if (b->spare) {
    item *j = b->spare;
    b->spare = j->next;
    free(j->text);
    free(j);
  }
}
static int f3(bus *b, ses *s) {
  int v = s->first ? s->first->v : 0;
  clear(b);
  return v;
}
static int f4(bus *b, ses *s) {
  drop1(s);
  return b->all && b->all->first ? b->all->first->v : 0;
}
static int f5(bus *b, ses *s, int k) {
  if (!k)
    return 0;
  drop1(s);
  return f5(b, s, k - 1) + b->n;
}
// wrong if they overlap
static int g1(bus *b, ses *s) {
  clear(b);
  return s->n;
}
static int g2(bus *b, ses *s) {
  item *i = b->all->first;
  drop1(s);
  return i ? i->v : 0;
}
static int g3(bus *b, ses *s) {
  item *i = s->first;
  clear(b);
  return i ? i->v : 0;
}
static int g4(bus *b, ses *s) {
  ses *p = b->all;
  f1(b, s);
  item *i = p->first;
  drop1(s);
  return i->v;
}
static int g5(bus *b, ses *s, int k) {
  if (!k)
    return s->n;
  if (k == 1)
    clear(b);
  return g5(b, s, k - 1);
}
static int g6(bus *b, ses *s) { return g1(b, s); }
static int g7(bus *b, ses *s, int k) {
  if (k > 9)
    return g5(b, s, k);
  if (k)
    return f5(b, s, k);
  drop1(s);
  return 1;
}
static int h1(bus *b, ses *s, int k);
static int h2(bus *b, ses *s, int k) {
  if (k & 1)
    clear(b);
  return h1(b, s, k - 1);
}
static int h1(bus *b, ses *s, int k) {
  if (k < 1)
    return s->n;
  return h2(b, s, k);
}
static int k1(bus *b, ses *s, int k);
static int k2(bus *b, ses *s, int k) {
  if (k & 1)
    drop1(s);
  return k1(b, s, k - 1);
}
static int k1(bus *b, ses *s, int k) {
  if (k < 1)
    return s->n + b->n;
  return k2(b, s, k);
}
void use(bus *b) {
  ses *a = put(b, 1), *c = put(b, 2);
  f1(b, c);
  f2(b, c);
  f1(b, a);
  f4(b, c);
  f5(b, c, 3);
  k1(b, c, 3);
}
void use3(bus *b) {
  ses *a = put(b, 1), *c = put(b, 2);
  f3(b, c);
}
void w1(bus *b) {
  ses *a = put(b, 1), *c = put(b, 2);
// expected-error@+1 {{'c' and 'b' overlap, and 'g1' may change owners through argument 1 [weavec-safe:call-alias]}}
  g1(b, c);
}
void w2(bus *b) {
  ses *a = put(b, 1), *c = put(b, 2);
// expected-error@+1 {{'b' and 'c' overlap, and 'g2' may change owners through argument 2 [weavec-safe:call-alias]}}
  g2(b, c);
}
void w3(bus *b) {
  ses *a = put(b, 1), *c = put(b, 2);
// expected-error@+1 {{'c' and 'b' overlap, and 'g3' may change owners through argument 1 [weavec-safe:call-alias]}}
  g3(b, c);
}
void w4(bus *b) {
  ses *a = put(b, 1), *c = put(b, 2);
// expected-error@+1 {{'b' and 'c' overlap, and 'g4' may change owners through argument 2 [weavec-safe:call-alias]}}
  g4(b, c);
}
void w5(bus *b) {
  ses *a = put(b, 1), *c = put(b, 2);
// expected-error@+1 {{'c' and 'b' overlap, and 'g5' may change owners through argument 1 [weavec-safe:call-alias]}}
  g5(b, c, 2);
}
void w6(bus *b) {
  ses *a = put(b, 1), *c = put(b, 2);
// expected-error@+1 {{'c' and 'b' overlap, and 'g6' may change owners through argument 1 [weavec-safe:call-alias]}}
  g6(b, c);
}
void w7(bus *b) {
  ses *a = put(b, 1), *c = put(b, 2);
// expected-error@+1 {{'c' and 'b' overlap, and 'g7' may change owners through argument 1 [weavec-safe:call-alias]}}
  g7(b, c, 2);
}
void w8(bus *b) {
  ses *a = put(b, 1), *c = put(b, 2);
// expected-error@+1 {{'c' and 'b' overlap, and 'h1' may change owners through argument 1 [weavec-safe:call-alias]}}
  h1(b, c, 2);
}
void w9(bus *b) {
  ses *a = put(b, 1), *c = put(b, 2);
// expected-error@+1 {{'c' and 'b' overlap, and 'h2' may change owners through argument 1 [weavec-safe:call-alias]}}
  h2(b, c, 2);
}
int w10(bus *b) {
  ses *a = put(b, 1), *c = put(b, 2);
  f3(b, c);
// expected-error@+1 {{'c' was taken from 'b' before the call to 'f3', which may release or replace what 'b' owns [weavec-safe:stale-borrow]}}
  return c->n;
}
int w11(bus *b) {
  ses *a = put(b, 1), *c = put(b, 2);
  item *i = c->first;
  f1(b, c);
// expected-error@+1 {{'i' was taken from 'c' before the call to 'f1', which may release or replace what 'c' owns [weavec-safe:stale-borrow]}}
  return i->v;
}
