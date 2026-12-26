// The lists of <sys/queue.h>: the fixer includes <weavec/queue.h>, whose lists
// own their nodes (RFC 0043, amendment 151).
// RUN: %convert %s
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <sys/queue.h>
#ifndef TAILQ_FOREACH_SAFE
#define TAILQ_FOREACH_SAFE(v, h, f, t)                                         \
  for ((v) = (h)->tqh_first; (v) && ((t) = (v)->f.tqe_next, 1); (v) = (t))
#endif
// A scheduler: tasks move between a run queue and a wait list; a cache of
// names.
struct task {
  int id;
  int wait;
  TAILQ_ENTRY(task) link;
};
TAILQ_HEAD(tasks, task);
struct sched {
  struct tasks ready, waiting;
  int ran;
};
static struct tasks boot = TAILQ_HEAD_INITIALIZER(boot);
static void sched_init(struct sched *s) {
  TAILQ_INIT(&s->ready);
  TAILQ_INIT(&s->waiting);
  s->ran = 0;
}
static void spawn(struct sched *s, int id, int wait) {
  struct task *t = malloc(sizeof *t);
  if (!t)
    abort();
  t->id = id;
  t->wait = wait;
  if (wait)
    TAILQ_INSERT_TAIL(&s->waiting, t, link);
  else
    TAILQ_INSERT_TAIL(&s->ready, t, link);
}
static void tick(struct sched *s) {
  struct task *t, *next;
  TAILQ_FOREACH_SAFE(t, &s->waiting, link, next)
  if (--t->wait == 0) {
    TAILQ_REMOVE(&s->waiting, t, link);
    TAILQ_INSERT_TAIL(&s->ready, t, link);
  }
  if ((t = TAILQ_FIRST(&s->ready)) != NULL) {
    TAILQ_REMOVE(&s->ready, t, link);
    printf("run %d\n", t->id);
    s->ran++;
    if (t->id % 2) {
      t->wait = 2;
      t->id++;
      TAILQ_INSERT_TAIL(&s->waiting, t, link);
    } else
      free(t);
  }
}
struct name {
  char *text;
  SLIST_ENTRY(name) next;
};
SLIST_HEAD(names, name);
static struct name *lookup(struct names *l, const char *text) {
  struct name *n;
  SLIST_FOREACH(n, l, next) if (strcmp(n->text, text) == 0) return n;
  if ((n = calloc(1, sizeof *n)) == NULL || (n->text = strdup(text)) == NULL)
    abort();
  SLIST_INSERT_HEAD(l, n, next);
  return n;
}
static void names_free(struct names *l) {
  while (!SLIST_EMPTY(l)) {
    struct name *n = SLIST_FIRST(l);
    SLIST_REMOVE_HEAD(l, next);
    free(n->text);
    free(n);
  }
}
struct conn {
  int fd;
  LIST_ENTRY(conn) all;
};
static LIST_HEAD(, conn) conns = LIST_HEAD_INITIALIZER(conns);
static struct conn *conn_open(int fd) {
  struct conn *c = calloc(1, sizeof *c);
  if (!c)
    abort();
  c->fd = fd;
  LIST_INSERT_HEAD(&conns, c, all);
  return c;
}
static void conn_close(struct conn *c) {
  LIST_REMOVE(c, all);
  free(c);
}
int main(void) {
  struct sched s;
  sched_init(&s);
  for (int i = 0; i < 5; i++)
    spawn(&s, i, i % 3);
  for (int i = 0; i < 12; i++)
    tick(&s);
  printf("%d ran, %s %s %d\n", s.ran, TAILQ_EMPTY(&s.ready) ? "idle" : "busy",
         TAILQ_EMPTY(&s.waiting) ? "done" : "waiting", TAILQ_EMPTY(&boot));
  struct names l;
  SLIST_INIT(&l);
  printf("%d %d\n", lookup(&l, "a") == lookup(&l, "a"),
         lookup(&l, "a") == lookup(&l, "b"));
  names_free(&l);
  struct conn *a = conn_open(1), *b = conn_open(2);
  conn_open(3);
  conn_close(b);
  conn_close(a);
  struct conn *c;
  LIST_FOREACH(c, &conns, all) printf("%d\n", c->fd);
  while ((c = LIST_FIRST(&conns)))
    conn_close(c);
}
