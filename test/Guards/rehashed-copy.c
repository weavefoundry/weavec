// A table whose struct is copied and filled anew (RFC 0043, amendment 345):
// what was copied is null when the function that fills it runs, which one that
// refuses leaves.
// RUN: %weavec_cc -O0 -g -fweavec-safe %s -o %t0 && %t0 | FileCheck %s
// RUN: %weavec_cc -O2 -g -fweavec-safe %s -o %t2 && %t2 | FileCheck %s
// RUN: %weavec_cc -O2 -g -fweavec-safe -fweavec-safe-checks=full %s -o %tf && %tf | FileCheck %s
// CHECK: 60 of 128, 141010, 1
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
struct slot {
  char *WEAVEC_OWNED key;
  int v;
};
struct map {
  unsigned char *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) ctrl;
  struct slot *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) slots;
  size_t cap, used;
};
static bool map_alloc(struct map *m, size_t cap) {
  unsigned char *ctrl = malloc(cap);
  struct slot *slots = calloc(cap, sizeof *slots);
  if (!ctrl || !slots) {
    free(ctrl);
    free(slots);
    return false;
  }
  memset(ctrl, 0, cap);
  m->ctrl = ctrl;
  m->slots = slots;
  m->cap = cap;
  m->used = 0;
  return true;
}
static void map_init(struct map *m, size_t cap) {
  m->ctrl = calloc(cap, 1);
  m->slots = calloc(cap, sizeof *m->slots);
  m->cap = cap;
  if (!m->ctrl || !m->slots)
    abort();
  m->used = 0;
}
static size_t place(const struct map *m, const char *key) {
  size_t i = key[0] % m->cap;
  while (m->ctrl[i])
    i = (i + 1) % m->cap;
  return i;
}
bool grow(struct map *m) {
  struct map old = *m;
  if (!map_alloc(m, old.cap * 2)) {
    *m = old;
    return false;
  }
  for (size_t i = 0; i < old.cap; i++) {
    if (!old.ctrl[i])
      continue;
    size_t at = place(m, old.slots[i].key);
    m->ctrl[at] = 1;
    m->slots[at] = old.slots[i];
    m->used++;
  }
  free(old.ctrl);
  free(old.slots);
  return true;
}
void grow2(struct map *m) {
  struct map old = *m;
  map_init(m, old.cap * 2);
  for (size_t i = 0; i < old.cap; i++) {
    if (!old.ctrl[i])
      continue;
    size_t at = place(m, old.slots[i].key);
    m->ctrl[at] = 1;
    m->slots[at] = old.slots[i];
    m->used++;
  }
  free(old.ctrl);
  free(old.slots);
}
bool grow3(struct map *m) {
  struct map next = {0};
  if (!map_alloc(&next, m->cap * 2))
    return false;
  for (size_t i = 0; i < m->cap; i++) {
    if (!m->ctrl[i])
      continue;
    size_t at = place(&next, m->slots[i].key);
    next.ctrl[at] = 1;
    next.slots[at] = m->slots[i];
    next.used++;
  }
  free(m->ctrl);
  free(m->slots);
  *m = next;
  return true;
}
static void put(struct map *m, const char *key, int v) {
  if (m->used * 4 >= m->cap * 3) {
    if (m->cap < 16) {
      if (!grow(m))
        abort();
    } else if (m->cap < 40)
      grow2(m);
    else if (!grow3(m))
      abort();
  }
  size_t at = place(m, key);
  m->ctrl[at] = 1;
  m->slots[at].key = strdup(key);
  m->slots[at].v = v;
  m->used++;
}
static bool fail(struct map *m, size_t cap) {
  if (cap > 10)
    return false;
  return map_alloc(m, cap);
}
static bool refuse(struct map *m) {
  struct map old = *m;
  if (!fail(m, old.cap * 2)) {
    if (m->ctrl || m->slots)
      abort();
    *m = old;
    return false;
  }
  for (size_t i = 0; i < old.cap; i++)
    free(old.slots[i].key);
  free(old.ctrl);
  free(old.slots);
  return true;
}
int main(void) {
  struct map m = {0};
  if (!map_alloc(&m, 4))
    return 1;
  char key[] = "a";
  for (int i = 0; i < 60; i++) {
    key[0] = (char)(40 + i);
    put(&m, key, i);
  }
  bool kept = !refuse(&m);
  long sum = 0;
  for (size_t i = 0; i < m.cap; i++)
    if (m.ctrl[i])
      sum += m.slots[i].v * m.slots[i].key[0];
  printf("%zu of %zu, %ld, %d\n", m.used, m.cap, sum, kept);
  for (size_t i = 0; i < m.cap; i++)
    free(m.slots[i].key);
  free(m.ctrl);
  free(m.slots);
  return 0;
}
