// Tasks with mailboxes that run in turns. Each has a state and a function
// that releases it, which may be null (RFC 0043, amendment 342).
// RUN: %convert %s
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum status { READY, WAITING, DONE };
struct message {
  struct message *next;
  int from;
  char text[32];
};
struct mailbox {
  struct message *first, *last;
  int count;
};
struct task;
typedef enum status (*step_fn)(struct task *self);
struct task {
  int id;
  char *name;
  enum status status;
  step_fn step;
  void *state;
  void (*drop)(void *state);
  struct mailbox box;
  struct kernel *kernel;
  struct task *next;
  int steps;
};
struct kernel {
  struct task *tasks;
  struct task *current;
  int next_id;
  int alive;
  int switches;
};

static struct task *spawn(struct kernel *k, const char *name, step_fn step,
                          void *state, void (*drop)(void *)) {
  struct task *t = calloc(1, sizeof *t);
  if (!t) {
    if (drop)
      drop(state);
    return NULL;
  }
  t->name = strdup(name);
  if (!t->name) {
    if (drop)
      drop(state);
    free(t);
    return NULL;
  }
  t->id = ++k->next_id;
  t->step = step;
  t->state = state;
  t->drop = drop;
  t->kernel = k;
  struct task **at = &k->tasks;
  while (*at)
    at = &(*at)->next;
  *at = t;
  k->alive++;
  return t;
}
static struct task *find(struct kernel *k, int id) {
  for (struct task *t = k->tasks; t; t = t->next)
    if (t->id == id)
      return t;
  return NULL;
}
static bool post(struct kernel *k, int from, int to, const char *text) {
  struct task *t = find(k, to);
  if (!t || t->status == DONE)
    return false;
  struct message *m = calloc(1, sizeof *m);
  if (!m)
    return false;
  m->from = from;
  snprintf(m->text, sizeof m->text, "%s", text);
  if (t->box.last)
    t->box.last->next = m;
  else
    t->box.first = m;
  t->box.last = m;
  t->box.count++;
  if (t->status == WAITING)
    t->status = READY;
  return true;
}
static struct message *receive(struct task *t) {
  struct message *m = t->box.first;
  if (!m)
    return NULL;
  t->box.first = m->next;
  if (!t->box.first)
    t->box.last = NULL;
  m->next = NULL;
  t->box.count--;
  return m;
}
static void task_free(struct task *t) {
  struct message *m;
  while ((m = receive(t)) != NULL)
    free(m);
  if (t->drop)
    t->drop(t->state);
  free(t->name);
  free(t);
}
static void reap(struct kernel *k) {
  struct task **at = &k->tasks;
  while (*at) {
    struct task *t = *at;
    if (t->status == DONE) {
      *at = t->next;
      printf("[%s ends after %d steps]\n", t->name, t->steps);
      task_free(t);
      k->alive--;
    } else
      at = &t->next;
  }
}
static bool run(struct kernel *k, int limit) {
  for (int round = 0; round < limit; round++) {
    bool any = false;
    for (struct task *t = k->tasks; t; t = t->next) {
      if (t->status != READY)
        continue;
      k->current = t;
      t->status = t->step(t);
      t->steps++;
      k->switches++;
      any = true;
    }
    k->current = NULL;
    reap(k);
    if (!any)
      return k->alive == 0;
  }
  return false;
}
struct counter {
  int left;
  int to;
};
static enum status count_step(struct task *self) {
  struct counter *c = self->state;
  char text[32];
  if (c->left == 0) {
    post(self->kernel, self->id, c->to, "stop");
    return DONE;
  }
  snprintf(text, sizeof text, "%d", c->left--);
  post(self->kernel, self->id, c->to, text);
  return READY;
}
struct adder {
  long sum;
  int seen;
};
static enum status add_step(struct task *self) {
  struct adder *a = self->state;
  struct message *m = receive(self);
  if (!m)
    return WAITING;
  bool stop = strcmp(m->text, "stop") == 0;
  if (!stop) {
    a->sum += strtol(m->text, NULL, 10);
    a->seen++;
  }
  printf("%s got '%s' from %d\n", self->name, m->text, m->from);
  free(m);
  if (!stop)
    return READY;
  printf("sum %ld of %d\n", a->sum, a->seen);
  return DONE;
}
static enum status idle_step(struct task *self) {
  (void)self;
  return WAITING;
}

static int start(struct kernel *k) {
  struct adder *a = calloc(1, sizeof *a);
  if (!a)
    return 1;
  struct task *adder = spawn(k, "adder", add_step, a, free);
  if (!adder)
    return 1;
  struct counter *c = malloc(sizeof *c);
  if (!c)
    return 1;
  *c = (struct counter){.left = 3, .to = adder->id};
  if (!spawn(k, "counter", count_step, c, free))
    return 1;
  return spawn(k, "idle", idle_step, NULL, NULL) == NULL;
}
int main(void) {
  struct kernel k = {0};
  int failed = start(&k);
  if (!failed) {
    bool done = run(&k, 50);
    printf("%s, %d alive, %d switches\n", done ? "done" : "blocked", k.alive,
           k.switches);
    post(&k, 0, k.tasks->id, "left");
  }
  while (k.tasks) {
    struct task *t = k.tasks;
    k.tasks = t->next;
    printf("drop %s with %d\n", t->name, t->box.count);
    task_free(t);
  }
  return failed;
}
