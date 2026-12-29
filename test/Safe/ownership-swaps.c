// RFC 0043 amendment 212: a swap may be given one object twice.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdbool.h>
#include <stdlib.h>
#include <weavec.h>
struct job {
  int due;
  char *WEAVEC_OWNED name;
  char *WEAVEC_OWNED note;
};
struct heap {
  struct job *WEAVEC_OWNED WEAVEC_COUNTED_BY(count) jobs;
  int count;
};
/* Accepted: each part goes to the same part, so that nothing is lost where
   both are one job. */
static void swap(struct job *a, struct job *b) {
  struct job kept = *a;
  *a = *b;
  *b = kept;
}
static void swapNames(struct job *a, struct job *b) {
  if (a == b)
    return;
  char *name = a->name;
  a->name = b->name;
  b->name = name;
}
void up(struct heap *h, int i) {
  while (i > 0 && h->jobs[(i - 1) / 2].due > h->jobs[i].due) {
    swap(&h->jobs[i], &h->jobs[(i - 1) / 2]);
    i = (i - 1) / 2;
  }
}
void names(struct heap *h, int i, int j) {
  swapNames(&h->jobs[i], &h->jobs[j]);
}
/* Not a swap: with one job it frees what it then has. */
static void replace(struct job *a, struct job *b) {
  free(a->name);
  a->name = b->name;
  b->name = NULL;
}
void replaces(struct heap *h, int i, int j) {
  // expected-error@+1 {{'&h->jobs[j]' and '&h->jobs[i]' overlap, and 'replace' may change owners through argument 1 [weavec-safe:call-alias]}}
  replace(&h->jobs[i], &h->jobs[j]);
}
/* Between two members: not told apart from what would lose one. */
static void crosses(struct job *a, struct job *b) {
  char *name = a->name;
  a->name = b->note;
  b->note = name;
}
void cross(struct heap *h, int i, int j) {
  // expected-error@+1 {{'&h->jobs[j]' and '&h->jobs[i]' overlap, and 'crosses' may change owners through argument 1 [weavec-safe:call-alias]}}
  crosses(&h->jobs[i], &h->jobs[j]);
}
/* It moves a job on, and calls something. */
static void clear(struct job *a) {
  free(a->name);
  a->name = NULL;
}
static void moves(struct job *a, struct job *b) {
  clear(a);
  struct job kept = *a;
  *a = *b;
  *b = kept;
}
void move(struct heap *h, int i, int j) {
  // expected-error@+1 {{'&h->jobs[j]' and '&h->jobs[i]' overlap, and 'moves' may change owners through argument 1 [weavec-safe:call-alias]}}
  moves(&h->jobs[i], &h->jobs[j]);
}
/* One in what the other owns: the first node would own itself. */
struct node {
  struct node *WEAVEC_OWNED next;
  struct node *WEAVEC_OWNED kids[4];
};
static void swapNodes(struct node * WEAVEC_OWNED * a,
                      struct node * WEAVEC_OWNED * b) {
  struct node *kept = *a;
  *a = *b;
  *b = kept;
}
void nested(struct node * WEAVEC_OWNED * n) {
  if (*n)
    // expected-error@+1 {{'&(*n)->next' and 'n' overlap, and 'swapNodes' may change owners through argument 1 [weavec-safe:call-alias]}}
    swapNodes(n, &(*n)->next);
}
void beside(struct node *n, int i, int j) {
  if (i >= 0 && i < 4 && j >= 0 && j < 4)
    swapNodes(&n->kids[i], &n->kids[j]);
}
