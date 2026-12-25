// RFC 0061: an entry is in the chain of its bucket and in a list by use, where
// a function puts it. The one that the program releases the entries along owns
// them; the other refers to them.
// RUN: rm -rf %t && mkdir -p %t && cp %s %t/cache.c
// RUN: cd %t && %weavec fix cache.c -- | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --check-prefix=FIXED < %t/cache.c
// RUN: cd %t && %weavec check cache.c -- | FileCheck %s --check-prefix=CLEAN
// FIX: 0 after
// CLEAN: no errors
// FIXED: {{^}}  struct entry *chain;
// FIXED: {{^}}  struct entry *prev, *WEAVEC_OWNED next;
// FIXED: {{^}}  struct entry *buckets[16];
// FIXED: {{^}}  struct entry *WEAVEC_OWNED head;
// FIXED: {{^}}  struct entry *tail;
// FIXED: {{^}}static void put_first(struct cache *c, struct entry *WEAVEC_OWNED e) {
// FIXED: {{^}}struct entry *cache_get(struct cache *c, int key) {
#include <stdlib.h>
#include <string.h>

struct entry {
  int key;
  struct entry *chain;
  struct entry *prev, *next;
};
struct cache {
  struct entry *buckets[16];
  struct entry *head;
  struct entry *tail;
  int count;
};

static void take_out(struct cache *c, struct entry *e) {
  if (e->prev)
    e->prev->next = e->next;
  else
    c->head = e->next;
  if (e->next)
    e->next->prev = e->prev;
  else
    c->tail = e->prev;
  e->prev = e->next = NULL;
}
static void put_first(struct cache *c, struct entry *e) {
  e->prev = NULL;
  e->next = c->head;
  if (c->head)
    c->head->prev = e;
  c->head = e;
  if (!c->tail)
    c->tail = e;
}
static void evict(struct cache *c) {
  struct entry *last = c->tail;
  if (!last)
    return;
  take_out(c, last);
  struct entry **link = &c->buckets[last->key % 16u];
  while (*link != last)
    link = &(*link)->chain;
  *link = last->chain;
  free(last);
  c->count--;
}
struct entry *cache_get(struct cache *c, int key) {
  for (struct entry *e = c->buckets[key % 16u]; e; e = e->chain)
    if (e->key == key) {
      take_out(c, e);
      put_first(c, e);
      return e;
    }
  return NULL;
}
int cache_add(struct cache *c, int key) {
  if (c->count == 32)
    evict(c);
  struct entry *e = calloc(1, sizeof *e);
  if (!e)
    return -1;
  e->key = key;
  e->chain = c->buckets[key % 16u];
  c->buckets[key % 16u] = e;
  put_first(c, e);
  c->count++;
  return 0;
}
void cache_clear(struct cache *c) {
  struct entry *e = c->head;
  while (e) {
    struct entry *next = e->next;
    free(e);
    e = next;
  }
  memset(c, 0, sizeof *c);
}
