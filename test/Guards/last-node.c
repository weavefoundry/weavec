// The last node of a list is taken out from the tail, and the first is put in
// where the tail says that there is none: the program tests that the list says
// so too (RFC 0043, amendments 152 and 153).
// RUN: %weavec_cc -O0 -fweavec-safe %s -o %t && env WEAVEC_RT_LEAKS=1 %t | FileCheck %s --check-prefix=FINE
// RUN: %weavec_cc -O2 -fweavec-safe -fweavec-checks=verify %s -o %t && %t 2>&1 | FileCheck %s --check-prefix=FINE
// RUN: %weavec_cc -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t && env WEAVEC_RT_LEAKS=1 %t | FileCheck %s --check-prefix=FINE
// RUN: %weavec_cc -O2 -g -fweavec-safe %s -o %t && env WEAVEC_RT_LEAKS=1 %t | FileCheck %s --check-prefix=FINE
// RUN: not --crash %t link 2>&1 | FileCheck %s --check-prefix=LINK
// RUN: not --crash %t only 2>&1 | FileCheck %s --check-prefix=ONLY
// RUN: not --crash %t tail 2>&1 | FileCheck %s --check-prefix=TAIL
// RUN: not --crash %t rest 2>&1 | FileCheck %s --check-prefix=REST
// FINE: 1 2 3 4 5 ;
// FINE-NEXT: 1 2 3 4 5 ;
// LINK: weavec: owner-leak at {{.*}}last-node.c:[[#]]{{(:[0-9]+)?}}: 'j' is taken out of 'j->prev->next', which owns another block
// ONLY: weavec: owner-leak at {{.*}}last-node.c:[[#]]{{(:[0-9]+)?}}: 'j' is taken out of 'q->head', which owns another block
// TAIL: weavec: owner-leak at {{.*}}last-node.c:[[#]]{{(:[0-9]+)?}}: 'q->head' is assigned over while it owns a block
// REST: weavec: owner-leak at {{.*}}last-node.c:[[#]]{{(:[0-9]+)?}}: 'j' is released while 'j->next' owns a block
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct job {
  int id;
  struct job *WEAVEC_OWNED next;
  struct job *prev;
};
struct dq {
  struct job *WEAVEC_OWNED head;
  struct job *tail;
};
static void push(struct dq *q, int id) {
  struct job *j = calloc(1, sizeof *j);
  if (!j)
    abort();
  j->id = id;
  j->next = q->head;
  if (q->head)
    q->head->prev = j;
  else
    q->tail = j;
  q->head = j;
}
static void append(struct dq *q, int id) {
  struct job *j = calloc(1, sizeof *j);
  if (!j)
    abort();
  j->id = id;
  j->prev = q->tail;
  if (q->tail)
    q->tail->next = j;
  else
    q->head = j;
  q->tail = j;
}
static int pop(struct dq *q) {
  struct job *j = q->tail;
  if (!j)
    return 0;
  if (j->prev)
    j->prev->next = NULL;
  else
    q->head = NULL;
  q->tail = j->prev;
  int id = j->id;
  free(j);
  return id;
}
static struct job *WEAVEC_OWNED take(struct dq *q) {
  struct job *j = q->tail;
  if (!j)
    return NULL;
  q->tail = j->prev;
  if (q->tail)
    q->tail->next = NULL;
  else
    q->head = NULL;
  return j;
}
int main(int argc, char **argv) {
  const char *what = argc > 1 ? argv[1] : "";
  struct dq q = {0};
  for (int i = 5; i > 0; i--)
    push(&q, i);
  if (q.head && q.tail && strcmp(what, "link") == 0)
    q.tail->prev = q.head;
  if (q.tail && strcmp(what, "only") == 0)
    q.tail->prev = NULL;
  if (strcmp(what, "tail") == 0) {
    q.tail = NULL;
    append(&q, 6);
  }
  if (q.head && strcmp(what, "rest") == 0)
    q.tail = q.head->next;
  int ids[8], n = 0;
  if (*what)
    while ((ids[n] = pop(&q)) != 0)
      n++;
  struct job *j;
  while ((j = take(&q)) != NULL) {
    ids[n++] = j->id;
    free(j);
  }
  while (n > 0)
    printf("%d ", ids[--n]);
  puts(";");
  for (int i = 1; i < 6; i++)
    append(&q, i);
  while ((ids[n] = pop(&q)) != 0)
    n++;
  while (n > 0)
    printf("%d ", ids[--n]);
  puts(";");
  if (q.head)
    abort();
  return 0;
}
