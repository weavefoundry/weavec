// RFC 0061 amendment 36: a node that two structures hold has one owner, also
// where it is stored in one of them through a pointer to the place, which a
// function finds: the list by use, whose nodes are released, and not the chains
// of the hash table.
// RUN: rm -rf %t && mkdir -p %t && cp %s %t/f.c
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix f.c | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --input-file=%t/f.c
// RUN: %weavec_cc -O2 %s -o %t/before && %t/before | FileCheck %s --check-prefix=OUT
// RUN: %weavec_cc -O2 -fweavec-safe %t/f.c -o %t/after && %t/after | FileCheck %s --check-prefix=OUT
// FIX: errors before, 0 after
// OUT: {{^}}k0=0 k0=0 k0=0 k0=0 k0=0 k4:100 k0:0 k3:9 5 0 3{{$}}
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// CHECK: struct entry *prev, *WEAVEC_OWNED next;
// CHECK-NEXT: struct entry *chain;
// CHECK: struct entry **WEAVEC_OWNED buckets;
// CHECK: struct entry *WEAVEC_OWNED first, *last;
// CHECK: static struct entry **slot(struct lru *c WEAVEC_LIFETIMEBOUND, const char *key) {
struct entry {
  char *key;
  int value;
  struct entry *prev, *next;
  struct entry *chain;
};
struct lru {
  struct entry **buckets;
  size_t nbuckets, size, limit;
  struct entry *first, *last;
  unsigned long hits, misses;
};
static unsigned long hash(const char *s) {
  unsigned long h = 5381;
  while (*s)
    h = h * 33 + (unsigned char)*s++;
  return h;
}
static struct lru *lru_new(size_t limit) {
  struct lru *c = calloc(1, sizeof(struct lru));
  if (!c)
    return NULL;
  c->nbuckets = limit * 2;
  c->limit = limit;
  c->buckets = calloc(c->nbuckets, sizeof(struct entry *));
  if (!c->buckets) {
    free(c);
    return NULL;
  }
  return c;
}
static void unlink_use(struct lru *c, struct entry *e) {
  if (e->prev)
    e->prev->next = e->next;
  else
    c->first = e->next;
  if (e->next)
    e->next->prev = e->prev;
  else
    c->last = e->prev;
  e->prev = e->next = NULL;
}
static void push_front(struct lru *c, struct entry *e) {
  e->next = c->first;
  e->prev = NULL;
  if (c->first)
    c->first->prev = e;
  else
    c->last = e;
  c->first = e;
}
static struct entry **slot(struct lru *c, const char *key) {
  struct entry **p = &c->buckets[hash(key) % c->nbuckets];
  while (*p && strcmp((*p)->key, key) != 0)
    p = &(*p)->chain;
  return p;
}
static void evict(struct lru *c) {
  struct entry *old = c->last;
  if (!old)
    return;
  struct entry **p = slot(c, old->key);
  *p = old->chain;
  unlink_use(c, old);
  free(old->key);
  free(old);
  c->size--;
}
static int lru_get(struct lru *c, const char *key, int *value) {
  struct entry *e = *slot(c, key);
  if (!e) {
    c->misses++;
    return 0;
  }
  c->hits++;
  unlink_use(c, e);
  push_front(c, e);
  *value = e->value;
  return 1;
}
static int lru_put(struct lru *c, const char *key, int value) {
  struct entry **p = slot(c, key);
  struct entry *was = *p;
  if (was) {
    was->value = value;
    unlink_use(c, was);
    push_front(c, was);
    return 0;
  }
  if (c->size == c->limit) {
    evict(c);
    p = slot(c, key);
  }
  struct entry *e = calloc(1, sizeof *e);
  if (!e)
    return -1;
  e->key = strdup(key);
  e->value = value;
  *p = e;
  push_front(c, e);
  c->size++;
  return 1;
}
static void lru_free(struct lru *c) {
  struct entry *e = c->first;
  while (e) {
    struct entry *next = e->next;
    free(e->key);
    free(e);
    e = next;
  }
  free(c->buckets);
  free(c);
}
int main(void) {
  struct lru *c = lru_new(3);
  int v = 0;
  char key[8];
  for (int i = 0; i < 5; i++) {
    snprintf(key, sizeof key, "k%d", i);
    lru_put(c, key, i * i);
    if (lru_get(c, "k0", &v))
      printf("k0=%d ", v);
  }
  lru_put(c, "k4", 100);
  for (struct entry *e = c->first; e; e = e->next)
    printf("%s:%d ", e->key, e->value);
  printf("%lu %lu %zu\n", c->hits, c->misses, c->size);
  lru_free(c);
  return 0;
}
