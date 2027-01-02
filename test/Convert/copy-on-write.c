// Persistent lists of counted chunks that versions share: a count released
// in a loop, and a function that counts one more owner and returns it.
// RUN: %convert %s
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { WIDTH = 4 };

struct chunk {
  int refs;
  int count;
  int items[WIDTH];
  struct chunk *next;
};

struct version {
  struct chunk *first;
  char *label;
};

struct history {
  struct version *versions;
  size_t count, capacity, current;
};

static struct chunk *chunk_retain(struct chunk *c) {
  if (c)
    c->refs++;
  return c;
}

static void chunk_release(struct chunk *c) {
  while (c && --c->refs == 0) {
    struct chunk *next = c->next;
    free(c);
    c = next;
  }
}

static struct chunk *chunk_new(struct chunk *next) {
  struct chunk *c = calloc(1, sizeof *c);
  if (!c) {
    chunk_release(next);
    return NULL;
  }
  c->refs = 1;
  c->next = next;
  return c;
}

static struct chunk *push(const struct chunk *from, int value) {
  if (!from) {
    struct chunk *c = chunk_new(NULL);
    if (c)
      c->items[c->count++] = value;
    return c;
  }
  if (!from->next && from->count == WIDTH) {
    struct chunk *last = chunk_new(NULL);
    if (!last)
      return NULL;
    last->items[last->count++] = value;
    struct chunk *copy = chunk_new(last);
    if (!copy)
      return NULL;
    memcpy(copy->items, from->items, sizeof copy->items);
    copy->count = from->count;
    return copy;
  }
  struct chunk *rest = NULL;
  if (from->next) {
    rest = push(from->next, value);
    if (!rest)
      return NULL;
  }
  struct chunk *copy = chunk_new(rest);
  if (!copy)
    return NULL;
  memcpy(copy->items, from->items, sizeof copy->items);
  copy->count = from->count;
  if (!from->next)
    copy->items[copy->count++] = value;
  return copy;
}

static struct chunk *set(struct chunk *from, int index, int value) {
  if (!from)
    return NULL;
  struct chunk *copy;
  if (index < from->count) {
    copy = chunk_new(chunk_retain(from->next));
    if (!copy)
      return NULL;
    memcpy(copy->items, from->items, sizeof copy->items);
    copy->count = from->count;
    copy->items[index] = value;
    return copy;
  }
  struct chunk *rest = set(from->next, index - from->count, value);
  if (!rest)
    return NULL;
  copy = chunk_new(rest);
  if (!copy)
    return NULL;
  memcpy(copy->items, from->items, sizeof copy->items);
  copy->count = from->count;
  return copy;
}

static void version_clear(struct version *v) {
  chunk_release(v->first);
  v->first = NULL;
  free(v->label);
  v->label = NULL;
}

static bool commit(struct history *h, struct chunk *first, const char *label) {
  if (!first)
    return false;
  while (h->count > h->current + 1)
    version_clear(&h->versions[--h->count]);
  if (h->count == h->capacity) {
    size_t capacity = h->capacity ? h->capacity * 2 : 4;
    struct version *versions =
        realloc(h->versions, capacity * sizeof *versions);
    if (!versions) {
      chunk_release(first);
      return false;
    }
    h->versions = versions;
    h->capacity = capacity;
  }
  struct version v = {.first = first, .label = strdup(label)};
  h->versions[h->count] = v;
  h->current = h->count++;
  return true;
}

static struct chunk *now(const struct history *h) {
  return h->count ? h->versions[h->current].first : NULL;
}

static bool undo(struct history *h) {
  if (h->current == 0)
    return false;
  h->current--;
  return true;
}

static bool redo(struct history *h) {
  if (h->current + 1 >= h->count)
    return false;
  h->current++;
  return true;
}

static void show(const struct history *h) {
  printf("%-12s", h->count ? h->versions[h->current].label : "(none)");
  for (const struct chunk *c = now(h); c; c = c->next) {
    for (int i = 0; i < c->count; i++)
      printf(" %d", c->items[i]);
    if (c->next)
      printf(c->refs > 1 || c->next->refs > 1 ? " |*" : " |");
  }
  printf("\n");
}

static void history_free(struct history *h) {
  while (h->count)
    version_clear(&h->versions[--h->count]);
  free(h->versions);
  h->versions = NULL;
  h->capacity = h->current = 0;
}

int main(void) {
  struct history h = {0};
  for (int i = 0; i < 10; i++) {
    char label[16];
    snprintf(label, sizeof label, "push %d", i);
    commit(&h, push(now(&h), i * i), label);
  }
  show(&h);
  commit(&h, set(now(&h), 1, -1), "set 1");
  show(&h);
  commit(&h, set(now(&h), 9, -9), "set 9");
  show(&h);
  if (!commit(&h, set(now(&h), 99, 0), "set 99"))
    printf("no such item\n");
  for (int i = 0; i < 4; i++)
    undo(&h);
  show(&h);
  redo(&h);
  show(&h);
  commit(&h, push(now(&h), 1000), "push 1000");
  show(&h);
  printf("%s\n", redo(&h) ? "redone" : "nothing to redo");
  struct chunk *kept = chunk_retain(now(&h));
  history_free(&h);
  int sum = 0;
  for (const struct chunk *c = kept; c; c = c->next)
    for (int i = 0; i < c->count; i++)
      sum += c->items[i];
  printf("%d\n", sum);
  chunk_release(kept);
  return 0;
}
