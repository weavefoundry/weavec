// The program's own hash runs while a table's elements move to a larger one,
// and looks at the old table: each element that was moved is null there (RFC
// 0043, amendment 346).
// RUN: %weavec_cc -O0 -g -fweavec-safe %s -o %t0 && %t0 | FileCheck %s
// RUN: %weavec_cc -O2 -g -fweavec-safe %s -o %t2 && %t2 | FileCheck %s
// RUN: %weavec_cc -O2 -g -fweavec-safe -fweavec-safe-checks=full %s -o %tf && %tf | FileCheck %s
// CHECK: 6 of 16, 775, 27 null, 21 full
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
struct slot {
  char *WEAVEC_OWNED key;
  int v;
};
struct table {
  size_t (*hash)(const char *key);
  struct slot *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) slots;
  size_t cap, used;
};
static size_t nulls, full;
static const struct slot *WEAVEC_BORROWED watched;
static size_t watched_count;
static size_t hash(const char *key) {
  size_t h = 5381;
  while (*key)
    h = h * 33 + (unsigned char)*key++;
  return h;
}
static size_t place(const struct slot *WEAVEC_COUNTED_BY(cap) slots, size_t cap,
                    size_t h) {
  size_t i = h % cap;
  while (slots[i].key)
    i = (i + 1) % cap;
  return i;
}
static bool grow(struct table *t) {
  size_t cap = t->cap ? t->cap * 2 : 4;
  struct slot *slots = calloc(cap, sizeof *slots);
  if (!slots)
    return false;
  for (size_t i = 0; i < t->cap; i++) {
    if (!t->slots[i].key)
      continue;
    size_t h = t->hash(t->slots[i].key);
    slots[place(slots, cap, h)] = t->slots[i];
  }
  free(t->slots);
  t->slots = slots;
  t->cap = cap;
  return true;
}
static bool put(struct table *t, const char *key, int v) {
  if ((t->used + 1) * 4 > t->cap * 3 && !grow(t))
    return false;
  char *copy = strdup(key);
  if (!copy)
    return false;
  size_t at = place(t->slots, t->cap, t->hash(key));
  t->slots[at].key = copy;
  t->slots[at].v = v;
  t->used++;
  return true;
}
static size_t stale(const char *key) {
  size_t h = hash(key);
  for (size_t i = 0; watched && i < watched_count; i++)
    watched[i].key ? full++ : nulls++;
  return h;
}
int main(void) {
  struct table t = {.hash = hash};
  char key[] = "k0";
  for (int i = 0; i < 6; i++) {
    key[1] = (char)('0' + i);
    if (!put(&t, key, i))
      abort();
  }
  t.hash = stale;
  watched = t.slots;
  watched_count = t.cap;
  if (!grow(&t))
    abort();
  watched = NULL;
  long sum = 0;
  for (size_t i = 0; i < t.cap; i++)
    if (t.slots[i].key)
      sum += t.slots[i].v * t.slots[i].key[1];
  printf("%zu of %zu, %ld, %zu null, %zu full\n", t.used, t.cap, sum, nulls,
         full);
  for (size_t i = 0; i < t.cap; i++)
    free(t.slots[i].key);
  free(t.slots);
  return 0;
}
