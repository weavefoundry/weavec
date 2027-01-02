// A work queue, a ring of messages and a line splitter.
// RUN: %convert %s
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* A FIFO work queue, a message log ring and a line splitter. */
struct msg {
  int id;
  char *body;
  struct msg *next;
};
struct queue {
  struct msg *head, *tail;
  size_t count;
};

static struct msg *msg_new(int id, const char *body) {
  struct msg *m = malloc(sizeof *m);
  if (m == NULL) return NULL;
  m->id = id;
  m->body = strdup(body);
  m->next = NULL;
  if (m->body == NULL) {
    free(m);
    return NULL;
  }
  return m;
}
static void msg_free(struct msg *m) {
  if (m) {
    free(m->body);
    free(m);
  }
}
static void enqueue(struct queue *q, struct msg *m) {
  if (q->tail)
    q->tail->next = m;
  else
    q->head = m;
  q->tail = m;
  q->count++;
}
static struct msg *dequeue(struct queue *q) {
  struct msg *m = q->head;
  if (m == NULL) return NULL;
  q->head = m->next;
  if (q->head == NULL) q->tail = NULL;
  m->next = NULL;
  q->count--;
  return m;
}
static size_t drop_if(struct queue *q, int (*pred)(const struct msg *)) {
  size_t dropped = 0;
  struct queue keep = {0};
  struct msg *m;
  while ((m = dequeue(q)) != NULL) {
    if (pred(m)) {
      msg_free(m);
      dropped++;
    } else {
      enqueue(&keep, m);
    }
  }
  *q = keep;
  return dropped;
}
static void queue_clear(struct queue *q) {
  struct msg *m;
  while ((m = dequeue(q))) msg_free(m);
}
static int odd(const struct msg *m) { return m->id % 2; }

#define LOG_SIZE 4
struct log {
  char *lines[LOG_SIZE];
  unsigned at;
};
static void log_add(struct log *l, const char *line) {
  unsigned i = l->at++ % LOG_SIZE;
  free(l->lines[i]);
  l->lines[i] = strdup(line);
}
static void log_dump(const struct log *l) {
  for (unsigned i = 0; i < LOG_SIZE; i++) {
    const char *s = l->lines[(l->at + i) % LOG_SIZE];
    if (s) printf("log: %s\n", s);
  }
}
static void log_free(struct log *l) {
  for (int i = 0; i < LOG_SIZE; i++) {
    free(l->lines[i]);
    l->lines[i] = NULL;
  }
}

int main(void) {
  struct queue q = {0};
  struct log log = {0};
  char text[] = "alpha beta gamma delta epsilon zeta";
  int id = 0;
  for (char *w = strtok(text, " "); w; w = strtok(NULL, " ")) {
    struct msg *m = msg_new(++id, w);
    if (!m) break;
    enqueue(&q, m);
  }
  printf("%zu queued, %zu dropped\n", q.count, drop_if(&q, odd));
  struct msg *m = dequeue(&q);
  if (m) {
    log_add(&log, m->body);
    msg_free(m);
  }
  for (const struct msg *it = q.head; it; it = it->next) log_add(&log, it->body);
  log_add(&log, "one");
  log_add(&log, "two");
  log_dump(&log);
  log_free(&log);
  queue_clear(&q);
  return 0;
}
