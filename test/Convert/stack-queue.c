// RFC 0061 (amendment 61): a queue as a list that is turned around, and a
// stack of numbers: `reverse` returns what it stored in a link, and makes none.
//
// RUN: %convert %s

#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
typedef struct qnode {
  int value;
  struct qnode *next;
} qnode;
typedef struct {
  qnode *head, *tail;
  size_t len;
} queue;
void queue_init(queue *q) {
  q->head = q->tail = NULL;
  q->len = 0;
}
bool queue_push(queue *q, int v) {
  qnode *n = malloc(sizeof *n);
  if (!n)
    return false;
  n->value = v;
  n->next = NULL;
  if (q->tail)
    q->tail->next = n;
  else
    q->head = n;
  q->tail = n;
  q->len++;
  return true;
}
bool queue_pop(queue *q, int *out) {
  qnode *n = q->head;
  if (!n)
    return false;
  *out = n->value;
  q->head = n->next;
  if (!q->head)
    q->tail = NULL;
  free(n);
  q->len--;
  return true;
}
void queue_clear(queue *q) {
  int v;
  while (queue_pop(q, &v)) {
  }
}
typedef struct {
  double *items;
  int top, cap;
} stack;
void stack_init(stack *s, int cap) {
  s->items = malloc(sizeof(double) * (size_t)cap);
  s->top = 0;
  s->cap = s->items ? cap : 0;
}
void stack_push(stack *s, double d) {
  if (s->top == s->cap) {
    int cap = s->cap ? s->cap * 2 : 4;
    double *p = realloc(s->items, sizeof(double) * (size_t)cap);
    if (!p)
      abort();
    s->items = p;
    s->cap = cap;
  }
  s->items[s->top++] = d;
}
double stack_pop(stack *s) {
  assert(s->top > 0);
  return s->items[--s->top];
}
void stack_free(stack *s) {
  free(s->items);
  s->items = NULL;
  s->top = s->cap = 0;
}
static qnode *reverse(qnode *h) {
  qnode *prev = NULL;
  while (h) {
    qnode *next = h->next;
    h->next = prev;
    prev = h;
    h = next;
  }
  return prev;
}
int main(void) {
  queue q;
  queue_init(&q);
  for (int i = 0; i < 6; i++)
    if (!queue_push(&q, i * i))
      return 1;
  int v, sum = 0;
  queue_pop(&q, &v);
  q.tail = q.head;
  q.head = reverse(q.head);
  for (qnode *n = q.head; n; n = n->next)
    printf("%d ", n->value);
  while (queue_pop(&q, &v))
    sum += v;
  printf("%d\n", sum);
  queue_clear(&q);
  stack s;
  stack_init(&s, 1);
  for (int i = 0; i < 9; i++)
    stack_push(&s, i / 2.0);
  double d = 0;
  while (s.top)
    d = d * 2 + stack_pop(&s);
  printf("%.1f\n", d);
  stack_free(&s);
  return 0;
}
