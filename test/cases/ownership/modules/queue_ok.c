// RFC 0043: a queue with a pointer to its last node, written as a C programmer would,
// with no annotation but the owners and the counts; it runs clean.
// CLEAN
// FLAGS: -O2 -fweavec-safe
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

/* A FIFO with a tail reference, and a job struct with several owners. */
struct job {
  char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED_OR_NULL name;
  unsigned char *WEAVEC_OWNED WEAVEC_COUNTED_BY(size) payload;
  size_t size;
  struct job *WEAVEC_OWNED next;
};
struct queue {
  struct job *WEAVEC_OWNED head;
  struct job *tail;
  int len;
};

void job_free(struct job *WEAVEC_OWNED j) {
  while (j) {
    struct job *WEAVEC_OWNED next = j->next;
    free(j->name);
    free(j->payload);
    free(j);
    j = next;
  }
}

struct job *WEAVEC_OWNED job_new(const char *WEAVEC_NULL_TERMINATED name,
                                 const unsigned char *WEAVEC_COUNTED_BY(size) data, size_t size) {
  struct job *j = calloc(1, sizeof *j);
  char *copy = strdup(name);
  unsigned char *payload = malloc(size);
  if (!j || !copy || !payload) {
    free(payload);
    free(copy);
    free(j);
    return NULL;
  }
  memcpy(payload, data, size);
  j->name = copy;
  j->payload = payload;
  j->size = size;
  return j;
}

WEAVEC_GUARDED void queue_push(struct queue *q, struct job *WEAVEC_OWNED j) {
  if (!j)
    return;
  struct job *raw = j;
  if (q->tail)
    q->tail->next = j;
  else
    q->head = j;
  q->tail = raw;
  q->len++;
}

struct job *WEAVEC_OWNED queue_pop(struct queue *q) {
  struct job *WEAVEC_OWNED j = q->head;
  if (!j)
    return NULL;
  q->head = j->next;
  j->next = NULL;
  if (!q->head)
    q->tail = NULL;
  q->len--;
  return j;
}

void queue_free(struct queue *WEAVEC_DROPS q) {
  job_free(q->head);
  q->head = NULL;
  q->tail = NULL;
  q->len = 0;
}

int main(void) {
  struct queue q = {0};
  queue_push(&q, job_new("a", (const unsigned char *)"xy", 2));
  queue_push(&q, job_new("b", (const unsigned char *)"zw", 2));
  struct job *j = queue_pop(&q);
  if (j && j->name)
    printf("%s %d\n", j->name, q.len);
  job_free(j);
  queue_free(&q);
  return 0;
}
