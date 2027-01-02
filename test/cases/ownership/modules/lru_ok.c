// RFC 0043: a cache whose entries are linked by index, written as a C programmer would,
// with no annotation but the owners and the counts; it runs clean.
// CLEAN
// FLAGS: -O2 -fweavec-safe
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

/* Doubly linked by index in one array: head is the most recent. */
#define NONE ((size_t)-1)
struct entry {
  char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED_OR_NULL key;
  char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED_OR_NULL value;
  size_t prev, next;
};
struct lru {
  struct entry *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) entries;
  size_t cap, len, head, tail;
};

struct lru *WEAVEC_OWNED lru_new(size_t cap) {
  struct lru *c = calloc(1, sizeof *c);
  if (!c)
    return NULL;
  c->entries = calloc(cap, sizeof *c->entries);
  if (!c->entries) {
    free(c);
    return NULL;
  }
  c->cap = cap;
  c->head = c->tail = NONE;
  return c;
}

static void entry_clear(struct entry *WEAVEC_DROPS e) {
  free(e->key);
  free(e->value);
  e->key = NULL;
  e->value = NULL;
}

void lru_free(struct lru *WEAVEC_OWNED c) {
  if (c) {
    for (size_t i = 0; i < c->len; i++)
      entry_clear(&c->entries[i]);
    free(c->entries);
  }
  free(c);
}

static void unlink_entry(struct lru *c, size_t i) {
  struct entry *e = &c->entries[i];
  if (e->prev != NONE)
    c->entries[e->prev].next = e->next;
  else
    c->head = e->next;
  if (e->next != NONE)
    c->entries[e->next].prev = e->prev;
  else
    c->tail = e->prev;
}

static void push_front(struct lru *c, size_t i) {
  struct entry *e = &c->entries[i];
  e->prev = NONE;
  e->next = c->head;
  if (c->head != NONE)
    c->entries[c->head].prev = i;
  c->head = i;
  if (c->tail == NONE)
    c->tail = i;
}

static size_t find(const struct lru *c, const char *WEAVEC_NULL_TERMINATED key) {
  for (size_t i = c->head; i != NONE; i = c->entries[i].next)
    if (c->entries[i].key && strcmp(c->entries[i].key, key) == 0)
      return i;
  return NONE;
}

const char *WEAVEC_NULL_TERMINATED_OR_NULL
lru_get(struct lru *c WEAVEC_LIFETIMEBOUND, const char *WEAVEC_NULL_TERMINATED key) {
  size_t i = find(c, key);
  if (i == NONE)
    return NULL;
  unlink_entry(c, i);
  push_front(c, i);
  return c->entries[i].value;
}

int lru_put(struct lru *c, const char *WEAVEC_NULL_TERMINATED key,
            const char *WEAVEC_NULL_TERMINATED value) {
  char *v = strdup(value);
  if (!v)
    return -1;
  size_t i = find(c, key);
  if (i != NONE) {
    struct entry *e = &c->entries[i];
    free(e->value);
    e->value = v;
    unlink_entry(c, i);
    push_front(c, i);
    return 0;
  }
  char *k = strdup(key);
  if (!k) {
    free(v);
    return -1;
  }
  if (c->len < c->cap) {
    i = c->len++;
  } else {
    i = c->tail;
    unlink_entry(c, i);
    entry_clear(&c->entries[i]);
  }
  c->entries[i].key = k;
  c->entries[i].value = v;
  push_front(c, i);
  return 0;
}

int main(void) {
  struct lru *c = lru_new(2);
  if (!c)
    return 1;
  lru_put(c, "a", "1");
  lru_put(c, "b", "2");
  lru_get(c, "a");
  lru_put(c, "c", "3");
  const char *a = lru_get(c, "a");
  printf("%s\n", a ? a : "-");
  const char *b = lru_get(c, "b");
  printf("%s\n", b ? b : "-");
  lru_free(c);
  return 0;
}
