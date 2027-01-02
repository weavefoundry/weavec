// A table of processes by number, whose tree is made of references (RFC
// 0061 amendment 64).
// RUN: %convert %s
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct process {
  int pid;
  char *name;
  struct process *parent;
  struct process *children;
  struct process *sibling;
  struct process *hash_next;
  int *signals;
  int signal_count;
  bool zombie;
  int status;
};

#define BUCKETS 8

struct table {
  struct process *init;
  struct process *buckets[BUCKETS];
  int next_pid;
  int count;
};

static struct process *process_new(struct table *t, const char *name) {
  struct process *p = calloc(1, sizeof *p);
  if (!p)
    return NULL;
  p->name = strdup(name);
  if (!p->name) {
    free(p);
    return NULL;
  }
  p->pid = t->next_pid++;
  p->hash_next = t->buckets[p->pid % BUCKETS];
  t->buckets[p->pid % BUCKETS] = p;
  t->count++;
  return p;
}

static struct process *find(const struct table *t, int pid) {
  for (struct process *p = t->buckets[pid % BUCKETS]; p; p = p->hash_next)
    if (p->pid == pid)
      return p;
  return NULL;
}

static void unhash(struct table *t, struct process *p) {
  for (struct process **at = &t->buckets[p->pid % BUCKETS]; *at;
       at = &(*at)->hash_next)
    if (*at == p) {
      *at = p->hash_next;
      p->hash_next = NULL;
      t->count--;
      return;
    }
}

static bool table_init(struct table *t) {
  memset(t, 0, sizeof *t);
  t->next_pid = 1;
  t->init = process_new(t, "init");
  return t->init != NULL;
}

static int spawn(struct table *t, int parent, const char *name) {
  struct process *p = find(t, parent);
  if (!p || p->zombie)
    return -1;
  struct process *child = process_new(t, name);
  if (!child)
    return -1;
  child->parent = p;
  child->sibling = p->children;
  p->children = child;
  return child->pid;
}

static void unlink_child(struct process *p) {
  if (!p->parent)
    return;
  struct process **at = &p->parent->children;
  while (*at && *at != p)
    at = &(*at)->sibling;
  if (*at)
    *at = p->sibling;
  p->sibling = NULL;
  p->parent = NULL;
}

static void destroy(struct table *t, struct process *p) {
  unhash(t, p);
  unlink_child(p);
  free(p->signals);
  free(p->name);
  free(p);
}

static void adopt(struct process *to, struct process *from) {
  while (from->children) {
    struct process *child = from->children;
    from->children = child->sibling;
    child->parent = to;
    child->sibling = to->children;
    to->children = child;
  }
}

static bool finish(struct table *t, int pid, int status) {
  struct process *p = find(t, pid);
  if (!p || p == t->init || p->zombie)
    return false;
  p->zombie = true;
  p->status = status;
  adopt(t->init, p);
  return true;
}

static int reap(struct table *t, int parent, int *status) {
  struct process *p = find(t, parent);
  if (!p)
    return -1;
  for (struct process *child = p->children; child; child = child->sibling)
    if (child->zombie) {
      int pid = child->pid;
      *status = child->status;
      destroy(t, child);
      return pid;
    }
  return 0;
}

static bool signal_process(struct table *t, int pid, int number) {
  struct process *p = find(t, pid);
  if (!p)
    return false;
  int *signals =
      realloc(p->signals, (size_t)(p->signal_count + 1) * sizeof *signals);
  if (!signals)
    return false;
  signals[p->signal_count++] = number;
  p->signals = signals;
  return true;
}

static int deliver(struct table *t) {
  int delivered = 0;
  for (int i = 0; i < BUCKETS; i++)
    for (struct process *p = t->buckets[i]; p; p = p->hash_next) {
      for (int k = 0; k < p->signal_count; k++, delivered++)
        if (p->signals[k] == 9)
          finish(t, p->pid, 137);
      free(p->signals);
      p->signals = NULL;
      p->signal_count = 0;
    }
  return delivered;
}

static void show(const struct process *p, int depth) {
  printf("%*s%d %s%s\n", depth * 2, "", p->pid, p->name,
         p->zombie ? " <defunct>" : "");
  for (const struct process *child = p->children; child; child = child->sibling)
    show(child, depth + 1);
}

static void destroy_tree(struct table *t, struct process *p) {
  while (p->children)
    destroy_tree(t, p->children);
  destroy(t, p);
}

int main(void) {
  struct table t;
  if (!table_init(&t))
    return 1;
  int shell = spawn(&t, 1, "sh");
  int make = spawn(&t, shell, "make");
  int cc1 = spawn(&t, make, "cc");
  spawn(&t, make, "ld");
  spawn(&t, cc1, "as");
  show(t.init, 0);
  signal_process(&t, make, 1);
  signal_process(&t, make, 9);
  signal_process(&t, cc1, 2);
  printf("delivered %d\n", deliver(&t));
  show(t.init, 0);
  int status = 0;
  int pid = reap(&t, shell, &status);
  printf("reaped %d with %d, then %d\n", pid, status, reap(&t, shell, &status));
  finish(&t, cc1, 3);
  pid = reap(&t, 1, &status);
  printf("reaped %d with %d, %d left\n", pid, status, t.count);
  show(t.init, 0);
  destroy_tree(&t, t.init);
  printf("%d left\n", t.count);
}
