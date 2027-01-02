// Cooperative tasks that talk through bounded channels, run round-robin.
// (RFC 0061, amendment 62: what `send` does not take.)
// RUN: %convert %s
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef struct Message {
  char *text;
  int from;
} Message;
typedef struct Channel {
  Message *slots;
  size_t cap, head, count;
  bool closed;
  int refs;
} Channel;
typedef enum { RUN, WAIT, DONE } State;
typedef struct Task Task;
struct Task {
  int id, step;
  State (*run)(Task *);
  Channel *in, *out;
  void *data;
  void (*cleanup)(void *);
  Task *next;
};
static Channel *channel(size_t cap) {
  Channel *c = calloc(1, sizeof *c);
  if (!c)
    abort();
  c->slots = calloc(cap, sizeof *c->slots);
  if (!c->slots)
    abort();
  c->cap = cap;
  c->refs = 1;
  return c;
}
static Channel *hold(Channel *c) {
  if (c)
    c->refs++;
  return c;
}
static void drop(Channel *c) {
  if (!c || --c->refs > 0)
    return;
  while (c->count) {
    free(c->slots[c->head].text);
    c->head = (c->head + 1) % c->cap;
    c->count--;
  }
  free(c->slots);
  free(c);
}
static bool send(Channel *c, char *text, int from) {
  if (c->count == c->cap)
    return false;
  c->slots[(c->head + c->count) % c->cap] = (Message){text, from};
  c->count++;
  return true;
}
static bool receive(Channel *c, Message *out) {
  if (!c->count)
    return false;
  *out = c->slots[c->head];
  c->slots[c->head] = (Message){0};
  c->head = (c->head + 1) % c->cap;
  c->count--;
  return true;
}
struct Counter {
  int seen;
  size_t bytes;
};
static State producer(Task *t) {
  if (t->step == 5) {
    t->out->closed = true;
    return DONE;
  }
  char buf[32];
  snprintf(buf, sizeof buf, "item %d", t->step);
  char *text = strdup(buf);
  if (!text)
    abort();
  if (!send(t->out, text, t->id)) {
    free(text);
    return WAIT;
  }
  t->step++;
  return RUN;
}
static State upper(Task *t) {
  Message m;
  if (t->out->count == t->out->cap)
    return WAIT;
  if (!receive(t->in, &m)) {
    if (!t->in->closed)
      return WAIT;
    t->out->closed = true;
    return DONE;
  }
  for (char *p = m.text; *p; p++)
    if (*p >= 'a' && *p <= 'z')
      *p -= 32;
  send(t->out, m.text, t->id);
  return RUN;
}
static State printer(Task *t) {
  Message m;
  struct Counter *c = t->data;
  if (!receive(t->in, &m)) {
    if (!t->in->closed)
      return WAIT;
    printf("%d messages, %zu bytes\n", c->seen, c->bytes);
    return DONE;
  }
  c->seen++;
  c->bytes += strlen(m.text);
  printf("[%d] %s\n", m.from, m.text);
  free(m.text);
  return RUN;
}
static void spawn(Task **list, int id, State (*run)(Task *), Channel *in,
                  Channel *out, void *data, void (*cleanup)(void *)) {
  Task *t = calloc(1, sizeof *t);
  if (!t)
    abort();
  *t = (Task){.id = id,
              .run = run,
              .in = hold(in),
              .out = hold(out),
              .data = data,
              .cleanup = cleanup};
  while (*list)
    list = &(*list)->next;
  *list = t;
}
static void finish(Task *t) {
  drop(t->in);
  drop(t->out);
  if (t->cleanup)
    t->cleanup(t->data);
  else if (t->data)
    abort();
  free(t);
}
static int loop(Task **list) {
  int rounds = 0;
  while (*list) {
    rounds++;
    for (Task **at = list; *at;) {
      Task *t = *at;
      if (t->run(t) == DONE) {
        *at = t->next;
        finish(t);
      } else {
        at = &t->next;
      }
    }
  }
  return rounds;
}
int main(void) {
  Task *tasks = NULL;
  Channel *raw = channel(2), *loud = channel(1);
  struct Counter *c = calloc(1, sizeof *c);
  if (!c)
    abort();
  spawn(&tasks, 1, producer, NULL, raw, NULL, NULL);
  spawn(&tasks, 2, upper, raw, loud, NULL, NULL);
  spawn(&tasks, 3, printer, loud, NULL, c, free);
  drop(raw);
  drop(loud);
  printf("%d rounds\n", loop(&tasks));
}
