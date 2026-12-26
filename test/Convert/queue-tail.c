// A queue whose tail is the address of its last link (RFC 0043, amendment
// 148), emptied and filled again.
// RUN: %convert %s
#include <stdio.h>
#include <stdlib.h>
struct job {
  int id;
  struct job *next;
};
struct queue {
  struct job *head;
  struct job **tail;
};

static void init(struct queue *q) {
  q->head = NULL;
  q->tail = &q->head;
}
static int push(struct queue *q, int id) {
  struct job *j = malloc(sizeof *j);
  if (!j)
    return -1;
  j->id = id;
  j->next = NULL;
  *q->tail = j;
  q->tail = &j->next;
  return 0;
}
static int pop(struct queue *q) {
  struct job *j = q->head;
  if (!j)
    return -1;
  q->head = j->next;
  if (!q->head)
    q->tail = &q->head;
  int id = j->id;
  free(j);
  return id;
}
int main(void) {
  struct queue q;
  init(&q);
  for (int i = 0; i < 5; i++)
    push(&q, i);
  for (int id; (id = pop(&q)) >= 0;)
    printf("%d\n", id);
  push(&q, 7);
  push(&q, 8);
  for (int id; (id = pop(&q)) >= 0;)
    printf("%d\n", id);
  return 0;
}
