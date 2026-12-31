// Events in a heap by their time, and handlers found by name.
// RUN: %convert %s
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct event event;
typedef struct queue queue;
typedef void (*handler)(queue *q, event *e);

struct event {
  long when;
  unsigned id;
  char *payload;
  handler fn;
};

struct queue {
  event **heap;
  size_t len, cap;
  unsigned next_id;
  long now;
  FILE *log;
};

static int before(const event *a, const event *b) {
  if (a->when != b->when)
    return a->when < b->when;
  return a->id < b->id;
}

static void sift_up(queue *q, size_t i) {
  while (i > 0) {
    size_t p = (i - 1) / 2;
    if (!before(q->heap[i], q->heap[p]))
      break;
    event *t = q->heap[i];
    q->heap[i] = q->heap[p];
    q->heap[p] = t;
    i = p;
  }
}

static void sift_down(queue *q, size_t i) {
  for (;;) {
    size_t l = 2 * i + 1, r = l + 1, m = i;
    if (l < q->len && before(q->heap[l], q->heap[m]))
      m = l;
    if (r < q->len && before(q->heap[r], q->heap[m]))
      m = r;
    if (m == i)
      return;
    event *t = q->heap[i];
    q->heap[i] = q->heap[m];
    q->heap[m] = t;
    i = m;
  }
}

static void event_free(event *e) {
  if (!e)
    return;
  free(e->payload);
  free(e);
}

static unsigned post(queue *q, long delay, handler fn, const char *payload) {
  event *e = malloc(sizeof *e);
  if (!e)
    return 0;
  e->payload = payload ? strdup(payload) : NULL;
  if (payload && !e->payload) {
    free(e);
    return 0;
  }
  e->when = q->now + delay;
  e->id = ++q->next_id;
  e->fn = fn;
  if (q->len == q->cap) {
    size_t cap = q->cap ? q->cap * 2 : 4;
    event **heap = realloc(q->heap, cap * sizeof(event *));
    if (!heap) {
      event_free(e);
      return 0;
    }
    q->heap = heap;
    q->cap = cap;
  }
  q->heap[q->len] = e;
  sift_up(q, q->len++);
  return e->id;
}

static event *pop(queue *q) {
  if (q->len == 0)
    return NULL;
  event *top = q->heap[0];
  q->heap[0] = q->heap[--q->len];
  if (q->len > 0)
    sift_down(q, 0);
  return top;
}

static int cancel(queue *q, unsigned id) {
  for (size_t i = 0; i < q->len; i++) {
    if (q->heap[i]->id == id) {
      event *gone = q->heap[i];
      q->heap[i] = q->heap[--q->len];
      if (i < q->len) {
        sift_down(q, i);
        sift_up(q, i);
      }
      event_free(gone);
      return 1;
    }
  }
  return 0;
}

static void on_print(queue *q, event *e) {
  fprintf(q->log, "%ld: %s\n", q->now, e->payload ? e->payload : "-");
}

static void on_repeat(queue *q, event *e) {
  on_print(q, e);
  char *dash = e->payload ? strchr(e->payload, '-') : NULL;
  if (dash && strlen(e->payload) < 12) {
    char next[32];
    snprintf(next, sizeof next, "%s-", e->payload);
    post(q, 5, on_repeat, next);
  }
}

static int run(queue *q, long until) {
  int n = 0;
  while (q->len > 0 && q->heap[0]->when <= until) {
    event *e = pop(q);
    q->now = e->when;
    e->fn(q, e);
    event_free(e);
    n++;
  }
  q->now = until;
  return n;
}

static void queue_close(queue *q) {
  event *e;
  while ((e = pop(q)) != NULL)
    event_free(e);
  free(q->heap);
  q->heap = NULL;
  q->cap = 0;
}

int main(void) {
  queue q = {0};
  q.log = stdout;
  post(&q, 10, on_print, "ten");
  post(&q, 3, on_print, "three");
  unsigned gone = post(&q, 4, on_print, "never");
  post(&q, 1, on_repeat, "tick-");
  post(&q, 3, on_print, NULL);
  post(&q, 90, on_print, "late");
  printf("cancel %d %d\n", cancel(&q, gone), cancel(&q, 99));
  printf("ran %d\n", run(&q, 40));
  printf("left %zu at %ld\n", q.len, q.now);
  queue_close(&q);
  return 0;
}
