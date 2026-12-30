// A node whose link was moved into a local is given to a function that
// assigns the link before it reads it, or that compares it with null: the
// compiler clears it before the call (RFC 0043, amendment 257).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>
typedef struct job {
  struct job *WEAVEC_OWNED next;
  struct job *WEAVEC_OWNED kid;
  char *WEAVEC_OWNED s;
  int k;
} job;
typedef struct {
  job *WEAVEC_OWNED head;
} q;
static void push(q *l, job *WEAVEC_OWNED j) {
  j->next = l->head;
  l->head = j;
}
static void look(q *l, job *WEAVEC_OWNED j) {
  if (j->next)
    l->head->k++;
  j->next = l->head;
  l->head = j;
}
static void maybe(q *l, job *WEAVEC_OWNED j) {
  if (j->k)
    j->next = l->head;
// expected-error@+1 {{'l->head' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  l->head = j;
}
static void chain(job *WEAVEC_OWNED j) {
  while (j) {
    job *n = j->next;
    free(j->s);
    chain(j->kid);
    free(j);
    j = n;
  }
}
static void inner(q *l, job *WEAVEC_OWNED j) { push(l, j); }
static void kk(q *l, job *WEAVEC_OWNED j) {
  j->kid = l->head;
  l->head = j;
}
static void a1(q *l, q *a) {
  job *j = l->head;
  l->head = NULL;
  while (j) {
    job *n = j->next;
    push(a, j);
    j = n;
  }
}
static void a2(q *l, q *a) {
  job *j = l->head;
  l->head = NULL;
  while (j) {
    job *n = j->next;
// expected-error@+1 {{'j' is moved to 'look' while 'j->next' was moved out of it and not assigned [weavec-safe:owner-moved]}}
    look(a, j);
    j = n;
  }
}
static void a3(q *l, q *a) {
  job *j = l->head;
  l->head = NULL;
  while (j) {
    job *n = j->next;
// expected-error@+1 {{'j' is moved to 'chain' while 'j->next' was moved out of it and not assigned [weavec-safe:owner-moved]}}
    chain(j);
    j = n;
  }
}
static void a4(q *l, q *a) {
  job *j = l->head;
  l->head = NULL;
  while (j) {
    job *n = j->next;
    inner(a, j);
    j = n;
  }
}
static void a5(q *l, q *a) {
  job *j = l->head;
  if (!j)
    return;
  l->head = j->next;
  j->next = NULL;
  job *n = j->kid;
  kk(a, j);
  chain(n);
}
static void a6(q *l, q *a) {
  job *j = l->head;
  if (!j)
    return;
  l->head = j->next;
  push(a, j);
}
static void a7(q *l, q *a) {
  job *j = l->head;
  if (!j)
    return;
  l->head = j->next;
  push(a, j);
  if (j->next)
    a->head->k++;
}
static void a8(q *l, q *a, int c) {
  job *j = l->head;
  if (!j)
    return;
  if (c)
    l->head = j->next;
// expected-error@+1 {{'j' owns its block on some paths that lead here and only borrows one on others [weavec-safe:owner-moved]}}
  push(a, j);
}
static void a9(q *l, q *a) {
  job *j = l->head;
  if (!j)
    return;
  free(j->s);
  l->head = j->next;
// expected-error@+1 {{'j' is moved to 'push' while 'j->s' was moved out of it and not assigned [weavec-safe:owner-moved]}}
  push(a, j);
}
static void b2(q *l, q *a) {
  job *j = l->head;
  if (!j)
    return;
  l->head = j->next;
  j->next = NULL;
  inner(a, j);
}
static void b3(q *a) {
  job *j = calloc(1, sizeof *j);
  if (!j)
    return;
  inner(a, j);
}
static void b4(q *a) {
  job *j = calloc(1, sizeof *j);
  if (!j)
    return;
  j->next = calloc(1, sizeof *j);
// expected-error@+1 {{'j->next' is assigned over by 'inner' while it may still own its block [weavec-safe:owner-leak]}}
  inner(a, j);
}
