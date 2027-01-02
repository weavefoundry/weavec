// A new object that is released before the function stores what it was given
// below it, and one that is after that (RFC 0043, amendment 366).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
typedef struct job {
  char *WEAVEC_OWNED name;
  struct job *WEAVEC_OWNED next;
} job;
typedef struct runner {
  job *WEAVEC_OWNED all;
  int n;
} runner;
static void jf(job *WEAVEC_OWNED j) {
  free(j->name);
  free(j);
}
static void jf2(job *WEAVEC_OWNED j) {
  free(j->name);
  j->name = NULL;
  if (j->next)
    abort();
  free(j);
}
static job *add1(runner *r, const char *name) {
  job *j = calloc(1, sizeof *j);
  if (!j)
    return NULL;
  j->name = strdup(name);
  if (!j->name) {
    free(j);
    return NULL;
  }
  j->next = r->all;
  r->all = j;
  return j;
}
static job *add2(runner *r, const char *name) {
  job *j = calloc(1, sizeof *j);
  if (!j)
    return NULL;
  j->name = strdup(name);
  if (!j->name) {
    jf(j);
    return NULL;
  }
  j->next = r->all;
  r->all = j;
  return j;
}
static job *add3(runner *r, const char *name) {
  job *j = calloc(1, sizeof *j);
  if (!j)
    return NULL;
  j->name = strdup(name);
  if (!j->name) {
    free(j->name);
    free(j);
    return NULL;
  }
  j->next = r->all;
  r->all = j;
  return j;
}
static job *add4(runner *r, const char *name) {
  job *j = calloc(1, sizeof *j);
  if (!j)
    return NULL;
  j->name = strdup(name);
  if (!j->name) {
    jf2(j);
    return NULL;
  }
  j->next = r->all;
  r->all = j;
  return j;
}
static job *add5(runner *r, const char *name) {
  job *j = calloc(1, sizeof *j);
  if (!j)
    return NULL;
  if (!name) {
    jf(j);
    return NULL;
  }
  j->next = r->all;
  r->all = j;
  return j;
}
char u1(runner *r) {
  job *a = add1(r, "a");
  job *b = add1(r, "b");
  return a && b && a->name ? a->name[0] : 0;
}
char u2(runner *r) {
  job *a = add2(r, "a");
  job *b = add2(r, "b");
  return a && b && a->name ? a->name[0] : 0;
}
char u3(runner *r) {
  job *a = add3(r, "a");
  job *b = add3(r, "b");
  return a && b && a->name ? a->name[0] : 0;
}
char u4(runner *r) {
  job *a = add4(r, "a");
  job *b = add4(r, "b");
  return a && b && a->name ? a->name[0] : 0;
}
char u5(runner *r) {
  job *a = add5(r, "a");
  job *b = add5(r, "b");
  return a && b && a->name ? a->name[0] : 0;
}
static void jfa(job *WEAVEC_OWNED j) {
  while (j) {
    job *n = j->next;
    free(j->name);
    free(j);
    j = n;
  }
}
/* Each object of a loop is new: what it failed to fill is all that goes. */
static job *fill(runner *r, int n) {
  for (int i = 0; i < n; i++) {
    job *j = calloc(1, sizeof *j);
    if (!j)
      break;
    j->name = strdup("x");
    if (!j->name) {
      jfa(j);
      break;
    }
    j->next = r->all;
    r->all = j;
  }
  return r->all;
}
/* The list is below the new one when it goes. */
static job *late(runner *r, int n) {
  job *j = calloc(1, sizeof *j);
  if (!j)
    return NULL;
  j->next = r->all;
  r->all = NULL;
  if (n > 9) {
    jfa(j);
    return NULL;
  }
  r->all = j;
  return j;
}
static job *again(runner *r, int n) {
  job *j = calloc(1, sizeof *j);
  for (int i = 0; i < n; i++) {
    if (!j)
      return NULL;
    if (i == 3) {
      jfa(j);
      return NULL;
    }
    if (!j->next) {
      j->next = r->all;
      r->all = NULL;
    }
  }
// expected-error@+1 {{'j' owns a block and 'again' does not return an owner [weavec-safe:owner-leak]}}
  return j;
}
static job *jumps(runner *r, int n) {
  job *j = calloc(1, sizeof *j);
  if (!j)
    return NULL;
more:
  if (n > 9) {
    jfa(j);
    return NULL;
  }
  if (!j->next) {
    j->next = r->all;
    r->all = NULL;
    n += 5;
    goto more;
  }
// expected-error@+1 {{'j' owns a block and 'jumps' does not return an owner [weavec-safe:owner-leak]}}
  return j;
}
static void take(runner *r, job *j) {
  j->next = r->all;
  r->all = NULL;
}
static job *other(runner *r, int n) {
  job *j = calloc(1, sizeof *j);
  if (!j)
    return NULL;
  take(r, j);
  if (n > 9) {
    jfa(j);
    return NULL;
  }
  r->all = j;
  return j;
}
static job *alias(runner *r, int n) {
  job *j = calloc(1, sizeof *j);
  if (!j)
    return NULL;
  job *k = j;
  k->next = r->all;
  r->all = NULL;
  if (n > 9) {
    jfa(j);
    return NULL;
  }
  r->all = j;
  return j;
}
static job *outer(runner *r, int n) {
  job *j = NULL;
  for (int i = 0; i < n; i++) {
    jfa(j);
    j = calloc(1, sizeof *j);
    if (!j)
      return NULL;
    j->next = r->all;
    r->all = NULL;
  }
// expected-error@+1 {{'j' owns a block and 'outer' does not return an owner [weavec-safe:owner-leak]}}
  return j;
}
char w1(runner *r) {
  job *a = r->all;
  fill(r, 3);
  return a && a->name ? a->name[0] : 0;
}
char w2(runner *r) {
  job *a = r->all;
  job *b = late(r, 3);
// expected-error@+1 {{'a' was taken from 'r' before the call to 'late', which may release or replace what 'r' owns [weavec-safe:stale-borrow]}}
  return b && a && a->name ? a->name[0] : 0;
}
char w3(runner *r) {
  job *a = r->all;
// expected-error@+1 {{argument 1 of 'jfa' is an owner and 'again(r, 3)' is not an owner [weavec-safe:owner-source]}}
  jfa(again(r, 3));
// expected-error@+1 {{'a' was taken from 'r' before the call to 'again', which may release or replace what 'r' owns [weavec-safe:stale-borrow]}}
  return a && a->name ? a->name[0] : 0;
}
char w4(runner *r) {
  job *a = r->all;
// expected-error@+1 {{argument 1 of 'jfa' is an owner and 'jumps(r, 3)' is not an owner [weavec-safe:owner-source]}}
  jfa(jumps(r, 3));
// expected-error@+1 {{'a' was taken from 'r' before the call to 'jumps', which may release or replace what 'r' owns [weavec-safe:stale-borrow]}}
  return a && a->name ? a->name[0] : 0;
}
char w5(runner *r) {
  job *a = r->all;
  job *b = other(r, 3);
// expected-error@+1 {{'a' was taken from 'r' before the call to 'other', which may release or replace what 'r' owns [weavec-safe:stale-borrow]}}
  return b && a && a->name ? a->name[0] : 0;
}
char w6(runner *r) {
  job *a = r->all;
  job *b = alias(r, 3);
// expected-error@+1 {{'a' was taken from 'r' before the call to 'alias', which may release or replace what 'r' owns [weavec-safe:stale-borrow]}}
  return b && a && a->name ? a->name[0] : 0;
}
char w7(runner *r) {
  job *a = r->all;
  job *b = outer(r, 3);
// expected-error@+1 {{'a' was taken from 'r' before the call to 'outer', which may release or replace what 'r' owns [weavec-safe:stale-borrow]}}
  char c = a && a->name ? a->name[0] : 0;
// expected-error@+1 {{argument 1 of 'jfa' is an owner and 'b' is a borrow, not an owner [weavec-safe:owner-source]}}
  jfa(b);
  return c;
}
