// An array of pointers that own their blocks, and one of structs that do, with
// the usual ways to take an element out: from the end, with the last in its
// place, with the rest moved up, and all that match in one pass. None of them
// clears what it leaves (RFC 0043 amendment 136).
// RUN: %convert %s
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  char *title;
  int priority;
} task;

typedef struct {
  task **items;
  size_t len, cap;
} task_list;

typedef struct {
  char *name;
  int count;
} tag;

typedef struct {
  tag *tags;
  size_t len, cap;
} tag_list;

static task *task_new(const char *title, int priority) {
  task *t = malloc(sizeof *t);
  if (!t)
    abort();
  t->title = strdup(title);
  if (!t->title)
    abort();
  t->priority = priority;
  return t;
}

static void task_free(task *t) {
  if (!t)
    return;
  free(t->title);
  free(t);
}

static void push(task_list *l, task *t) {
  if (l->len == l->cap) {
    size_t cap = l->cap ? l->cap * 2 : 4;
    task **items = realloc(l->items, cap * sizeof *items);
    if (!items)
      abort();
    memset(items + l->cap, 0, (cap - l->cap) * sizeof *items);
    l->items = items;
    l->cap = cap;
  }
  l->items[l->len++] = t;
}

static task *pop(task_list *l) {
  if (l->len == 0)
    return NULL;
  return l->items[--l->len];
}

static void remove_fast(task_list *l, size_t i) {
  if (i >= l->len)
    return;
  task_free(l->items[i]);
  l->items[i] = l->items[--l->len];
}

static void remove_at(task_list *l, size_t i) {
  if (i >= l->len)
    return;
  task_free(l->items[i]);
  for (size_t j = i; j + 1 < l->len; j++)
    l->items[j] = l->items[j + 1];
  l->len--;
}

static size_t remove_below(task_list *l, int priority) {
  size_t kept = 0, before = l->len;
  for (size_t i = 0; i < l->len; i++) {
    if (l->items[i]->priority >= priority)
      l->items[kept++] = l->items[i];
    else
      task_free(l->items[i]);
  }
  l->len = kept;
  return before - kept;
}

static void sort(task_list *l) {
  for (size_t i = 1; i < l->len; i++) {
    task *t = l->items[i];
    size_t j = i;
    while (j > 0 && l->items[j - 1]->priority < t->priority) {
      l->items[j] = l->items[j - 1];
      j--;
    }
    l->items[j] = t;
  }
}

static void print(const char *what, const task_list *l) {
  printf("%s:", what);
  for (size_t i = 0; i < l->len; i++)
    printf(" %s/%d", l->items[i]->title, l->items[i]->priority);
  printf("\n");
}

static void clear(task_list *l) {
  while (l->len > 0)
    task_free(l->items[--l->len]);
  free(l->items);
  l->items = NULL;
  l->cap = 0;
}

static void count(tag_list *l, const char *name) {
  for (size_t i = 0; i < l->len; i++)
    if (strcmp(l->tags[i].name, name) == 0) {
      l->tags[i].count++;
      return;
    }
  if (l->len == l->cap) {
    size_t cap = l->cap ? l->cap * 2 : 4;
    tag *tags = realloc(l->tags, cap * sizeof *tags);
    if (!tags)
      abort();
    memset(tags + l->cap, 0, (cap - l->cap) * sizeof *tags);
    l->tags = tags;
    l->cap = cap;
  }
  l->tags[l->len].name = strdup(name);
  if (!l->tags[l->len].name)
    abort();
  l->tags[l->len].count = 1;
  l->len++;
}

static void drop_rare(tag_list *l) {
  size_t i = 0;
  while (i < l->len) {
    if (l->tags[i].count > 1) {
      i++;
      continue;
    }
    free(l->tags[i].name);
    l->tags[i] = l->tags[--l->len];
  }
}

int main(void) {
  task_list l = {0};
  static const char *names[] = {"ship", "test", "write", "plan",
                                "rest", "read", "call"};
  for (int i = 0; i < 7; i++)
    push(&l, task_new(names[i], (i * 5) % 7));
  print("all", &l);
  remove_fast(&l, 1);
  remove_fast(&l, l.len - 1);
  print("fast", &l);
  remove_at(&l, 0);
  remove_at(&l, l.len - 1);
  print("at", &l);
  push(&l, task_new("sleep", 9));
  push(&l, task_new("eat", 8));
  sort(&l);
  print("sorted", &l);
  printf("removed %zu\n", remove_below(&l, 3));
  print("kept", &l);
  task *last = pop(&l);
  if (last)
    printf("popped %s\n", last->title);
  task_free(last);
  print("left", &l);
  clear(&l);

  tag_list tags = {0};
  static const char *words[] = {"a", "b", "a", "c", "d", "b", "e"};
  for (int i = 0; i < 7; i++)
    count(&tags, words[i]);
  drop_rare(&tags);
  for (size_t i = 0; i < tags.len; i++)
    printf("%s %d\n", tags.tags[i].name, tags.tags[i].count);
  for (size_t i = 0; i < tags.len; i++)
    free(tags.tags[i].name);
  free(tags.tags);
  return 0;
}
