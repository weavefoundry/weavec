// A table whose struct is copied, filled anew and put back if that failed,
// and one whose elements move while the program's own hash runs: RFC 0043,
// amendments 345 and 346.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdbool.h>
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
  if (!m->ctrl || !m->slots)
    abort();
  m->cap = cap;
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
bool lost(struct map *m) {
  struct map old = *m;
  if (!map_alloc(m, old.cap * 2))
// expected-error@+2 {{returning while 'old.ctrl' may still own its block [weavec-safe:owner-leak]}}
// expected-error@+1 {{returning while 'old.slots' may still own its block [weavec-safe:owner-leak]}}
    return false;
  for (size_t i = 0; i < old.cap; i++)
    free(old.slots[i].key);
  free(old.ctrl);
  free(old.slots);
  return true;
}
bool twice(struct map *m) {
  struct map old = *m;
  if (!map_alloc(m, old.cap * 2)) {
    *m = old;
    return false;
  }
  for (size_t i = 0; i < old.cap; i++)
    free(old.slots[i].key);
  free(old.ctrl);
  free(old.slots);
// expected-error@+3 {{'old' is copied while 'old.ctrl' was moved out of it and not assigned [weavec-safe:owner-moved]}}
// expected-error@+2 {{'m->ctrl' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
// expected-error@+1 {{'m->slots' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  *m = old;
  return true;
}
static bool reads(struct map *m, size_t cap) {
  if (m->ctrl && m->ctrl[0])
    return false;
  return map_alloc(m, cap);
}
bool looks(struct map *m) {
  struct map old = *m;
// expected-error@+1 {{'m->ctrl' is moved out and still holds the pointer when 'reads' runs [weavec-safe:owner-slot]}}
  if (!reads(m, old.cap * 2)) {
// expected-error@+1 {{'m->ctrl' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
    *m = old;
    return false;
  }
  for (size_t i = 0; i < old.cap; i++)
    free(old.slots[i].key);
  free(old.ctrl);
  free(old.slots);
  return true;
}

struct table {
  size_t (*hash)(const void *key);
  void (*note)(void *key);
  struct slot *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) slots;
  size_t cap;
};
bool hashed(struct table *t) {
  size_t cap = t->cap * 2;
  struct slot *slots = calloc(cap, sizeof *slots);
  if (!slots)
    return false;
  for (size_t i = 0; i < t->cap; i++) {
    if (!t->slots[i].key)
      continue;
    size_t at = t->hash(t->slots[i].key) % cap;
    while (slots[at].key)
      at = (at + 1) % cap;
    slots[at] = t->slots[i];
  }
  free(t->slots);
  t->slots = slots;
  t->cap = cap;
  return true;
}
// A function that may change what it is given.
bool noted(struct table *t) {
  size_t cap = t->cap * 2;
  struct slot *slots = calloc(cap, sizeof *slots);
  if (!slots)
    return false;
  for (size_t i = 0; i < t->cap; i++) {
    if (!t->slots[i].key)
      continue;
    t->note(t->slots[i].key);
    size_t at = i;
// expected-error@+1 {{the owners in 't->slots[i]' are moved out and it still holds them [weavec-safe:owner-slot]}}
    slots[at] = t->slots[i];
  }
  free(t->slots);
  t->slots = slots;
  t->cap = cap;
  return true;
}
// One that is read again after it was moved.
bool again(struct table *t) {
  size_t cap = t->cap * 2, longest = 0;
  struct slot *slots = calloc(cap, sizeof *slots);
  if (!slots)
    return false;
  for (size_t i = 0; i < t->cap; i++) {
// expected-error@+1 {{the owners in 't->slots[i]' are moved out and it still holds them [weavec-safe:owner-slot]}}
    slots[i] = t->slots[i];
    longest += t->hash(t->slots[i].key);
  }
  free(t->slots);
  t->slots = slots;
  t->cap = cap;
  return longest != 0;
}
