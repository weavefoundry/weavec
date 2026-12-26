// RUN: %weavec_cc -std=gnu17 -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note -c %s -o %t.o
// RFC 0067 amendment 19: queues behind a lock whose nodes are linked both ways,
// and those of <weavec/queue.h>, whose tail is the address of a link.
#include <pthread.h>
#include <stdlib.h>
#include <weavec.h>
#include <weavec/queue.h>

struct job {
  int id;
  TAILQ_ENTRY(job) link;
};
TAILQ_HEAD(jobs, job);
struct pool {
  pthread_mutex_t lock;
  struct jobs waiting;
  long sum;
};
static void pool_init(struct pool *WEAVEC_UNSHARED WEAVEC_ESCAPES p) {
  if (pthread_mutex_init(&p->lock, NULL))
    abort();
  TAILQ_INIT(&p->waiting);
  p->sum = 0;
}
void pool_add(struct pool *WEAVEC_ESCAPES p, struct job *WEAVEC_OWNED j) {
  pthread_mutex_lock(&p->lock);
  TAILQ_INSERT_TAIL(&p->waiting, j, link);
  pthread_mutex_unlock(&p->lock);
}
void *pool_run(void *arg) {
  struct pool *p = arg;
  for (;;) {
    pthread_mutex_lock(&p->lock);
    struct job *j = TAILQ_FIRST(&p->waiting);
    if (!j) {
      pthread_mutex_unlock(&p->lock);
      return NULL;
    }
    TAILQ_REMOVE(&p->waiting, j, link);
    p->sum += j->id;
    pthread_mutex_unlock(&p->lock);
    j->id = 0; // (It is out of the list: this thread owns it.)
    free(j);
  }
}
int pool_start(void) {
  static struct pool p;
  pool_init(&p); // (What it keeps of `p` is in `p`.)
  pthread_t t;
  if (pthread_create(&t, NULL, pool_run, &p))
    return -1;
  return pthread_join(t, NULL);
}

struct node {
  int id;
  struct node *WEAVEC_OWNED next;
  struct node *prev;
};
struct list {
  pthread_mutex_t lock;
  struct node *WEAVEC_OWNED head;
  struct node *tail;
};
void add(struct list *l, struct node *WEAVEC_OWNED n) {
  pthread_mutex_lock(&l->lock);
  n->prev = l->tail;
  if (l->tail)
    l->tail->next = n;
  else
    l->head = n;
  l->tail = n;
  pthread_mutex_unlock(&l->lock);
}

// One that does not go into the list, or not before the lock is given back.
void linked_only(struct list *l, struct node *n) {
  pthread_mutex_lock(&l->lock);
  n->prev = l->tail; // expected-error {{'l->tail' points into what a lock guards, and is kept where the lock is not needed to use it [weavec-safe:escape]}}
  pthread_mutex_unlock(&l->lock);
  if (n->prev)
    n->prev->id++;
}
void linked_too_long(struct list *l, struct node *WEAVEC_OWNED n) {
  pthread_mutex_lock(&l->lock);
  n->prev = l->tail; // expected-error {{'l->tail' points into what a lock guards}}
  pthread_mutex_unlock(&l->lock);
  n->id = n->prev ? n->prev->id : 0;
  if (n->next)
    abort();
  free(n);
}
