// RFC 0043 amendment 240: a borrow is kept where the local that it was made
// from goes out of scope, and is then tested: the test says nothing of the
// local that is gone.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
typedef struct N {
  struct N *WEAVEC_OWNED next;
  struct N *WEAVEC_OWNED kids;
  char *WEAVEC_COUNTED_BY(4) WEAVEC_OWNED name;
  int v;
} N;
typedef struct L {
  N *WEAVEC_OWNED head;
  int n;
} L;
N *WEAVEC_OWNED mk(int v);
void drop(N *WEAVEC_OWNED n);
void append(L *l, N *WEAVEC_ESCAPES WEAVEC_OWNED n);
N *find(L *l WEAVEC_LIFETIMEBOUND, int v);
void clear(L *WEAVEC_DROPS l);
void removen(L *l, N *n);
int t1(L *a) {
  N *j = NULL;
  {
    N *m = mk(2);
    append(a, m);
    j = m;
  }
  if (j)
// expected-error@+1 {{'j' and 'a' overlap, and 'removen' may change owners through argument 1 [weavec-safe:call-alias]}}
    removen(a, j);
// expected-error@+1 {{'j' was taken from 'a' before the call to 'removen', which may release or replace what 'a' owns [weavec-safe:stale-borrow]}}
  return j->v;
}
int t2(L *a) {
  N *j = NULL;
  {
    N *m = mk(2);
    append(a, m);
    j = m;
  }
// expected-error@+1 {{'j' and 'a' overlap, and 'removen' may change owners through argument 1 [weavec-safe:call-alias]}}
  removen(a, j);
  if (j)
// expected-error@+1 {{'j' was taken from 'a' before the call to 'removen', which may release or replace what 'a' owns [weavec-safe:stale-borrow]}}
    return j->v;
  return 0;
}
int t3(L *a) {
  N *j = NULL;
  {
    N *m = mk(2);
    append(a, m);
    j = m;
  }
  if (j) {
// expected-error@+1 {{'j' and 'a' overlap, and 'removen' may change owners through argument 1 [weavec-safe:call-alias]}}
    removen(a, j);
// expected-error@+1 {{'j' was taken from 'a' before the call to 'removen', which may release or replace what 'a' owns [weavec-safe:stale-borrow]}}
    return j->v;
  }
  return 0;
}
int t4(L *a) {
  N *m = mk(2);
  append(a, m);
  if (m)
// expected-error@+1 {{'m' and 'a' overlap, and 'removen' may change owners through argument 1 [weavec-safe:call-alias]}}
    removen(a, m);
  if (m)
// expected-error@+1 {{'m' was taken from 'a' before the call to 'removen', which may release or replace what 'a' owns [weavec-safe:stale-borrow]}}
    return m->v;
  return 0;
}
int t5(L *a) {
  N *m = mk(2);
  append(a, m);
  N *j = m;
  if (j)
// expected-error@+1 {{'j' and 'a' overlap, and 'removen' may change owners through argument 1 [weavec-safe:call-alias]}}
    removen(a, j);
  if (j)
// expected-error@+1 {{'j' was taken from 'a' before the call to 'removen', which may release or replace what 'a' owns [weavec-safe:stale-borrow]}}
    return j->v;
  return 0;
}
int t6(L *a) {
  N *m = mk(2);
  append(a, m);
  N *j = m;
  if (j)
    return j->v;
  return 0;
}
int t7(L *a) {
  N *j = find(a, 1);
  if (j)
// expected-error@+1 {{'j' and 'a' overlap, and 'removen' may change owners through argument 1 [weavec-safe:call-alias]}}
    removen(a, j);
  if (j)
// expected-error@+1 {{'j' was taken from 'a' before the call to 'removen', which may release or replace what 'a' owns [weavec-safe:stale-borrow]}}
    return j->v;
  return 0;
}
int t8(L *a) {
  N *j;
  {
    N *m = mk(2);
    append(a, m);
    j = m;
  }
  if (j)
    clear(a);
  if (j)
// expected-error@+1 {{'j' was taken from 'a' before the call to 'clear', which may release or replace what 'a' owns [weavec-safe:stale-borrow]}}
    return j->v;
  return 0;
}
int t9(L *a) {
  N *j;
  {
    N *m = mk(2);
    append(a, m);
    j = m;
  }
  if (j) {
    drop(a->head);
    a->head = NULL;
  }
  if (j)
// expected-error@+1 {{'j' points into what 'a->head' owned before it was moved to 'drop' [weavec-safe:stale-borrow]}}
    return j->v;
  return 0;
}
int t10(L *a) {
  N *j;
  {
    N *m = mk(2);
    append(a, m);
    j = m;
  }
  clear(a);
// expected-error@+1 {{'j' was taken from 'a' before the call to 'clear', which may release or replace what 'a' owns [weavec-safe:stale-borrow]}}
  return j->v;
}
int t11(L *a) {
  N *j;
  {
    N *m = mk(2);
    append(a, m);
    j = m;
  }
  if (a)
    clear(a);
// expected-error@+1 {{'j' was taken from 'a' before the call to 'clear', which may release or replace what 'a' owns [weavec-safe:stale-borrow]}}
  return j->v;
}
int t12(L *a) {
  N *j;
  {
    N *m = mk(2);
    append(a, m);
    j = m;
  }
  if (!j)
    return 0;
  clear(a);
// expected-error@+1 {{'j' was taken from 'a' before the call to 'clear', which may release or replace what 'a' owns [weavec-safe:stale-borrow]}}
  return j->v;
}
int t13(L *a) {
  N *j;
  {
    N *m = mk(2);
    append(a, m);
    j = m;
  }
  int x = j->v;
  clear(a);
// expected-error@+1 {{'j' was taken from 'a' before the call to 'clear', which may release or replace what 'a' owns [weavec-safe:stale-borrow]}}
  return j->v + x;
}
int t14(L *a) {
  N *j;
  {
    N *m = mk(2);
    append(a, m);
    j = m;
  }
  if (!j)
  x:
    return 0;
  clear(a);
  if (j)
    goto x;
  return j->v;
}
int t15(L *a) {
  N *j;
  {
    N *m = mk(2);
    j = m;
    append(a, m);
  }
  if (j)
    clear(a);
// expected-error@+1 {{'j' was taken from 'a' before the call to 'clear', which may release or replace what 'a' owns [weavec-safe:stale-borrow]}}
  return j->v;
}
int t16(L *a) {
  N *j;
  {
    N *m = mk(2);
// expected-error@+1 {{'a->head' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
    a->head = m;
    j = m;
  }
  if (j)
    clear(a);
// expected-error@+1 {{'j' was taken from 'a' before the call to 'clear', which may release or replace what 'a' owns [weavec-safe:stale-borrow]}}
  return j->v;
}
int t17(L *a) {
  N *j;
  {
    N *m = find(a, 2);
    j = m;
  }
  if (j)
    clear(a);
// expected-error@+1 {{'j' was taken from 'a' before the call to 'clear', which may release or replace what 'a' owns [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
int t18(L *a) {
  N *j;
  {
    N *m = a->head;
    j = m;
  }
  if (j)
    clear(a);
// expected-error@+1 {{'j' was taken from 'a' before the call to 'clear', which may release or replace what 'a' owns [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
int t19(L *a) {
  N *j, *k;
  {
    N *m = mk(2);
    append(a, m);
    j = m;
    k = m;
  }
// expected-error@+1 {{'k' and 'a' overlap, and 'removen' may change owners through argument 1 [weavec-safe:call-alias]}}
  removen(a, k);
// expected-error@+1 {{'j' was taken from 'a' before the call to 'removen', which may release or replace what 'a' owns [weavec-safe:stale-borrow]}}
  return j->v;
}
int t20(L *a) {
  N *j, *k;
  {
    N *m = find(a, 2);
    if (!m)
      return 0;
    j = m;
    k = m;
  }
// expected-error@+1 {{'k' and 'a' overlap, and 'removen' may change owners through argument 1 [weavec-safe:call-alias]}}
  removen(a, k);
// expected-error@+1 {{'j' was taken from 'a' before the call to 'removen', which may release or replace what 'a' owns [weavec-safe:stale-borrow]}}
  return j->v;
}
int t21(void) {
  N *j, *k;
  {
    N *WEAVEC_OWNED m = mk(2);
    j = m;
    k = m;
    drop(m);
  }
// expected-error@+2 {{'j' points into what 'm' owned before it was moved to 'drop' [weavec-safe:stale-borrow]}}
// expected-error@+1 {{'k' points into what 'm' owned before it was moved to 'drop' [weavec-safe:stale-borrow]}}
  return j->v + k->v;
}
int t22(L *a, int c) {
  N *j = NULL;
  for (int i = 0; i < c; i++) {
    N *m = mk(i);
    if (j)
      j->v++;
    append(a, m);
    j = m;
  }
  clear(a);
// expected-error@+1 {{'j' was taken from 'a' before the call to 'clear', which may release or replace what 'a' owns [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
int t23(L *a, int c) {
  N *j = NULL;
  for (int i = 0; i < c; i++) {
    N *m = mk(i);
    if (j)
      j->v++;
    append(a, m);
    j = m;
  }
  return j ? j->v : 0;
}
int t24(L *a, int c) {
  N *j = NULL;
  for (int i = 0; i < c; i++) {
    N *m = mk(i);
    append(a, m);
    if (!j)
      j = m;
  }
  if (j) {
// expected-error@+1 {{'j' was taken from 'a' before the call to 'append', which may release or replace what 'a' owns [weavec-safe:stale-borrow]}}
    N *k = j->next;
    if (k)
      return k->v;
  }
  return 0;
}
int t25(L *a, int c) {
  N *j = NULL;
  for (int i = 0; i < c; i++) {
    N *m = mk(i);
    N *n = m;
    append(a, m);
    if (!j)
      j = n;
  }
  if (j) {
    clear(a);
// expected-error@+1 {{'j' was taken from 'a' before the call to 'append', which may release or replace what 'a' owns [weavec-safe:stale-borrow]}}
    return j->v;
  }
  return 0;
}
int t26(L *a, int c) {
  N *j;
  {
    N *m;
    N *n = m = find(a, c);
    j = n;
  }
  if (j) {
    clear(a);
// expected-error@+1 {{'j' was taken from 'a' before the call to 'clear', which may release or replace what 'a' owns [weavec-safe:stale-borrow]}}
    return j->v;
  }
  return 0;
}
