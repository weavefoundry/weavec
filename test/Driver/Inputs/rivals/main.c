#include <stdio.h>
#include <stdlib.h>

struct node {
  int value;
  struct node *next;
};
// One block is in `head` (or in the last node) and in `tail`.
struct queue {
  struct node *head, *tail;
};
void push(struct queue *q, int value) {
  struct node *n = malloc(sizeof *n);
  if (n == NULL)
    abort();
  n->value = value;
  n->next = NULL;
  if (q->tail != NULL)
    q->tail->next = n;
  else
    q->head = n;
  q->tail = n;
}
int pop(struct queue *q) {
  struct node *n = q->head;
  if (n == NULL)
    return -1;
  int value = n->value;
  q->head = n->next;
  if (q->head == NULL)
    q->tail = NULL;
  free(n);
  return value;
}

// The same in locals.
struct node *upto(int count) {
  struct node *first = NULL, *last = NULL;
  for (int i = 0; i < count; i++) {
    struct node *made = malloc(sizeof *made);
    if (made == NULL)
      abort();
    made->value = i;
    made->next = NULL;
    if (first == NULL) {
      first = last = made;
    } else {
      last->next = made;
      last = last->next;
    }
  }
  return first;
}
struct node *reverse(struct node *all) {
  struct node *done = NULL;
  while (all != NULL) {
    struct node *next = all->next;
    all->next = done;
    done = all;
    all = next;
  }
  return done;
}
void drop(struct node *all) {
  while (all != NULL) {
    struct node *next = all->next;
    free(all);
    all = next;
  }
}

// Two places that are given a block each, never the same one: both own.
struct tree {
  int key;
  struct tree *left, *right;
};
struct tree *leaf(int key) {
  struct tree *t = calloc(1, sizeof *t);
  if (t == NULL)
    abort();
  t->key = key;
  return t;
}
void grow(struct tree *at, int key) {
  struct tree *t = leaf(key);
  if (key < at->key) {
    if (at->left == NULL)
      at->left = t;
    else
      abort();
  } else if (at->right == NULL)
    at->right = t;
  else
    abort();
}
void fell(struct tree *t) {
  if (t == NULL)
    return;
  fell(t->left);
  fell(t->right);
  free(t);
}

int main(void) {
  struct queue q = {NULL, NULL};
  push(&q, 1);
  push(&q, 2);
  printf("%d ", pop(&q));
  printf("%d ", pop(&q));
  struct node *all = reverse(upto(3));
  printf("%d\n", all->value);
  drop(all);
  struct tree *t = leaf(4);
  grow(t, 2);
  grow(t, 6);
  fell(t);
  return 0;
}
