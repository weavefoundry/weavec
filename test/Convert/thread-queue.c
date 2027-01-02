// Threads that take jobs from a list of <sys/queue.h> behind a lock, and one
// that takes the newest first from a list of its own links (RFC 0067, amendment
// 19).
// RUN: %convert %s
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/queue.h>

struct job {
  int id;
  TAILQ_ENTRY(job) link;
};
TAILQ_HEAD(jobs, job);
struct pool {
  pthread_mutex_t lock;
  pthread_cond_t ready;
  struct jobs waiting;
  int closed;
  long sum;
};

struct entry {
  int value;
  struct entry *next, *prev;
};
struct stack {
  pthread_mutex_t lock;
  struct entry *first, *last;
};
static struct stack done = {PTHREAD_MUTEX_INITIALIZER, NULL, NULL};

static void keep(struct stack *s, int value) {
  struct entry *e = malloc(sizeof *e);
  if (!e)
    abort();
  e->value = value;
  e->next = NULL;
  pthread_mutex_lock(&s->lock);
  e->prev = s->last;
  if (s->last)
    s->last->next = e;
  else
    s->first = e;
  s->last = e;
  pthread_mutex_unlock(&s->lock);
}

static int newest(struct stack *s, int *value) {
  pthread_mutex_lock(&s->lock);
  struct entry *e = s->last;
  if (!e) {
    pthread_mutex_unlock(&s->lock);
    return 0;
  }
  s->last = e->prev;
  if (e->prev)
    e->prev->next = NULL;
  else
    s->first = NULL;
  pthread_mutex_unlock(&s->lock);
  *value = e->value;
  free(e);
  return 1;
}

static void submit(struct pool *p, int id) {
  struct job *j = malloc(sizeof *j);
  if (!j)
    abort();
  j->id = id;
  pthread_mutex_lock(&p->lock);
  TAILQ_INSERT_TAIL(&p->waiting, j, link);
  pthread_cond_signal(&p->ready);
  pthread_mutex_unlock(&p->lock);
}

static void *work(void *arg) {
  struct pool *p = arg;
  for (;;) {
    pthread_mutex_lock(&p->lock);
    while (TAILQ_EMPTY(&p->waiting) && !p->closed)
      pthread_cond_wait(&p->ready, &p->lock);
    struct job *j = TAILQ_FIRST(&p->waiting);
    if (!j) {
      pthread_mutex_unlock(&p->lock);
      return NULL;
    }
    TAILQ_REMOVE(&p->waiting, j, link);
    p->sum += j->id;
    pthread_mutex_unlock(&p->lock);
    if (j->id % 10 == 0)
      keep(&done, j->id);
    free(j);
  }
}

static void pool_init(struct pool *p) {
  if (pthread_mutex_init(&p->lock, NULL) || pthread_cond_init(&p->ready, NULL))
    abort();
  TAILQ_INIT(&p->waiting);
  p->closed = 0;
  p->sum = 0;
}

static void pool_drop(struct pool *p) {
  struct job *j;
  while ((j = TAILQ_FIRST(&p->waiting)) != NULL) {
    TAILQ_REMOVE(&p->waiting, j, link);
    free(j);
  }
  pthread_mutex_destroy(&p->lock);
  pthread_cond_destroy(&p->ready);
}

int main(void) {
  struct pool p;
  pthread_t threads[3];
  pool_init(&p);
  for (int i = 0; i < 3; i++)
    if (pthread_create(&threads[i], NULL, work, &p))
      abort();
  for (int i = 1; i <= 100; i++)
    submit(&p, i);
  pthread_mutex_lock(&p.lock);
  p.closed = 1;
  pthread_cond_broadcast(&p.ready);
  pthread_mutex_unlock(&p.lock);
  for (int i = 0; i < 3; i++)
    pthread_join(threads[i], NULL);
  printf("%ld\n", p.sum);
  int value, count = 0, total = 0;
  while (newest(&done, &value)) {
    count++;
    total += value;
  }
  printf("%d %d\n", count, total);
  pool_drop(&p);
  return 0;
}
