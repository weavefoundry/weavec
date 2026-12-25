// RFC 0043 amendment 27: a block is given to an owner that is reached through
// a reference; none is taken from one.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe -DRUN %s -o %t && %t
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct node {
  struct node *WEAVEC_OWNED next;
  char *WEAVEC_OWNED name;
  int v;
};
struct queue {
  struct node *WEAVEC_OWNED head;
  struct node *tail;
};

static int push(struct queue *q, int v) {
  struct node *n = calloc(1, sizeof *n);
  if (!n)
    return -1;
  n->v = v;
  if (q->head)
    q->tail->next = n;
  else
    q->head = n;
  q->tail = n;
  n->v++;
  return 0;
}
static int pop(struct queue *q) {
  struct node *WEAVEC_OWNED n = q->head;
  if (!n)
    return -1;
  q->head = n->next;
  n->next = NULL;
  if (!q->head)
    q->tail = NULL;
  int v = n->v;
  free(n->name);
  free(n);
  return v;
}
static void drain(struct queue *WEAVEC_DROPS q) {
  while (q->head)
    pop(q);
}
static void name_last(struct queue *q, const char *WEAVEC_NULL_TERMINATED s) {
  q->tail->name = strdup(s);
}

// Elements: the block that is stored over another's place frees none.
struct inner {
  int n;
  int keys[7];
  struct inner *WEAVEC_OWNED kids[8];
};
static struct inner *WEAVEC_OWNED inner_new(void) {
  return calloc(1, sizeof(struct inner));
}
static int split(struct inner *p, int i) {
  struct inner *y = p->kids[i];
  struct inner *z = inner_new();
  if (!z)
    return -1;
  z->n = 3;
  struct inner *also = z;
  p->kids[i + 1] = z;
  y->n = also->n;
  z->keys[0] = y->keys[y->n];
  return 0;
}

#ifndef RUN
// One that is not set on every path is not started.
int tail_first(struct queue *q, struct node *WEAVEC_OWNED n) {
  if (q->tail)
    q->tail->next = n;
  else
    q->head = n; // expected-error {{'q->head' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  q->tail = q->head;
  return 0;
}
int released_element(struct inner *p, int i) {
  struct inner *y = p->kids[i];
  free(p->kids[i + 1]);
  p->kids[i + 1] = NULL;
  return y->n; // expected-error {{'y' points into what 'p->kids[...]' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
}
int stored_element(struct inner *p, int i) {
  struct inner *z = inner_new();
  p->kids[i] = z;
  free(p->kids[i]);
  p->kids[i] = NULL;
  return z->n; // expected-error {{'z' points into what 'p->kids[...]' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
}
void drop(struct queue *q) {
  free(q->tail->name); // expected-error {{'q->tail->name' is reached through the reference 'q->tail' and cannot be moved or released from here [weavec-safe:owner-path]}}
}
void clear(struct queue *q) {
  q->tail->next = NULL; // expected-error {{'q->tail->next' is reached through the reference 'q->tail' and cannot be replaced from here [weavec-safe:owner-path]}}
}
void given_twice(struct queue *q) {
  struct node *n = calloc(1, sizeof *n);
  q->tail->next = n;
  free(n); // expected-error {{'n' is given up again after it was moved into 'q->tail->next' [weavec-safe:owner-moved]}}
}
#endif

int main(void) {
  struct inner *root = inner_new();
  if (!root)
    return 1;
  root->kids[0] = inner_new();
  int bad = !root->kids[0] || split(root, 0) != 0;
  for (int i = 0; i < 8; i++) {
    free(root->kids[i]);
    root->kids[i] = NULL;
  }
  free(root);
  if (bad)
    return 2;
  struct queue q = {0};
  int sum = 0;
  for (int i = 0; i < 5 && sum == 0; i++)
    sum = push(&q, i);
  name_last(&q, "last");
  for (int v = pop(&q); v >= 0; v = pop(&q))
    sum = sum * 10 + v;
  drain(&q);
  return sum != 12345;
}
