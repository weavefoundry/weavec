// RFC 0043 amendments 78 and 79: an element's block that grows, and a table
// whose elements move to a larger one.
// RUN: %weavec_cc -DACCEPT -fsyntax-only %s
// RUN: %weavec_cc -fsyntax-only -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// RUN: %weavec_cc -isystem %S/Inputs/fortified -fsyntax-only -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

WEAVEC_SAFE_FILE;

struct line {
  char *WEAVEC_OWNED text;
  size_t length;
};
struct editor {
  struct line *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) lines;
  size_t n;
};
struct slot {
  char *WEAVEC_OWNED key;
  int value, used;
};
struct map {
  struct slot *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) slots;
  size_t cap;
};
void log_line(const char *text);

int append(struct editor *e, size_t at, const char *s, size_t n) {
  struct line *l = &e->lines[at];
  char *grown = realloc(l->text, l->length + n + 1);
  if (!grown)
    return -1;
  memcpy(grown + l->length, s, n + 1);
  l->text = grown;
  l->length += n;
  return 0;
}
int resize(struct editor *e, size_t at, size_t n) {
  char *grown = realloc(e->lines[at].text, n);
  if (grown != NULL) {
    e->lines[at].text = grown;
    return 0;
  }
  return -1;
}
static struct slot *find(struct slot *slots, size_t cap, const char *key) {
  size_t i = (unsigned char)key[0] & (cap - 1);
  while (slots[i].used && strcmp(slots[i].key, key) != 0)
    i = (i + 1) & (cap - 1);
  return &slots[i];
}
int grow(struct map *m) {
  size_t cap = m->cap ? m->cap * 2 : 8;
  struct slot *slots = calloc(cap, sizeof *slots);
  if (!slots)
    return -1;
  for (size_t i = 0; i < m->cap; i++) {
    struct slot *old = &m->slots[i];
    if (!old->used)
      continue;
    struct slot *to = find(slots, cap, old->key);
    *to = *old;
  }
  free(m->slots);
  m->slots = slots;
  m->cap = cap;
  return 0;
}
int grow_members(struct map *m) {
  size_t cap = m->cap * 2;
  struct slot *slots = calloc(cap, sizeof *slots);
  if (!slots)
    return -1;
  for (size_t i = 0; i < m->cap; i++)
    if (m->slots[i].used) {
      struct slot *to = find(slots, cap, m->slots[i].key);
      *to = m->slots[i];
    }
  free(m->slots);
  m->slots = slots;
  m->cap = cap;
  return 0;
}

#ifndef ACCEPT
// The function goes on with the old pointer.
int untested(struct line *lines, size_t at, size_t n) {
  char *grown = realloc(lines[at].text, n); // expected-error {{'lines[at].text' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  if (!grown)
    n = 0;
  lines[at].text = grown;
  return n != 0;
}
int read_between(struct line *lines, size_t at, size_t n) {
  char *grown = realloc(lines[at].text, n); // expected-error {{'lines[at].text' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  if (!grown)
    return -1;
  log_line(lines[at].text);
  lines[at].text = grown;
  return 0;
}
// The array stays, or the element is read again.
void kept(struct map *m, struct slot *WEAVEC_COUNTED_BY(cap) to, size_t cap) {
  for (size_t i = 0; i < m->cap && i < cap; i++) {
    struct slot *old = &m->slots[i];
    free(to[i].key);
    to[i] = *old; // expected-error {{the owners in '*old' are moved out and it still holds them [weavec-safe:owner-slot]}}
  }
}
int twice(struct map *m, struct slot *a, struct slot *b) {
  for (size_t i = 0; i < m->cap; i++) {
    struct slot *old = &m->slots[i];
    free(a[i].key);
    a[i] = *old; // expected-error {{the owners in '*old' are moved out and it still holds them [weavec-safe:owner-slot]}}
    free(b[i].key);
    b[i] = *old;
  }
  free(m->slots);
  m->slots = NULL;
  m->cap = 0;
  return 0;
}
// It may leave with elements that the new table has too.
int leaves(struct map *m, struct slot *to) {
  for (size_t i = 0; i < m->cap; i++) {
    struct slot *old = &m->slots[i];
    if (old->value < 0)
      return -1;
    free(to[i].key);
    to[i] = *old; // expected-error {{the owners in '*old' are moved out and it still holds them [weavec-safe:owner-slot]}}
  }
  free(m->slots);
  m->slots = NULL;
  m->cap = 0;
  return 0;
}
// What it calls may see the table.
static struct slot *evict(struct map *m, struct slot *slots, size_t i) {
  free(m->slots[i].key);
  m->slots[i].key = NULL;
  return &slots[i];
}
void seen(struct map *m, struct slot *slots) {
  for (size_t i = 0; i < m->cap; i++) {
    struct slot *old = &m->slots[i];
    struct slot *to = evict(m, slots, i);
    // expected-error@+1 {{'old' was taken from 'm' before the call to 'evict', which may release or replace what 'm' owns}}
    *to = *old; // expected-error {{the owners in '*old' are moved out and it still holds them [weavec-safe:owner-slot]}}
  }
  free(m->slots);
  m->slots = NULL;
  m->cap = 0;
}
#endif
