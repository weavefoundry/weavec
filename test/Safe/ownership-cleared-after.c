// An element that a loop empties, and that the last statement of its turn
// sets to null (RFC 0043, amendment 319).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdbool.h>
#include <stdlib.h>
#include <weavec.h>
typedef struct node {
  struct node *WEAVEC_OWNED next;
  unsigned hash;
} node;
typedef struct map {
  node * WEAVEC_OWNED * WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) at;
  size_t cap;
} map;
bool rehash(map *m, size_t cap) {
  node *WEAVEC_OWNED *at = calloc(cap, sizeof *at);
  if (!at)
    return false;
  for (size_t i = 0; i < m->cap; i++) {
    node *n = m->at[i];
    while (n) {
      node *next = n->next;
      size_t j = n->hash % cap;
      n->next = at[j];
      at[j] = n;
      n = next;
    }
    m->at[i] = NULL;
  }
  free(m->at);
  m->at = at;
  m->cap = cap;
  return true;
}
// The array stays: each slot is null again.
void spill(map *m, map *to) {
  for (size_t i = 0; i < m->cap; i++) {
// expected-error@+1 {{'m->at[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    node *n = m->at[i];
    while (n) {
      node *next = n->next;
      size_t j = n->hash % to->cap;
      n->next = to->at[j];
      to->at[j] = n;
      n = next;
    }
    m->at[i] = NULL;
  }
}
void skips(map *m, node * WEAVEC_OWNED * WEAVEC_COUNTED_BY(cap) at,
           size_t cap) {
  for (size_t i = 0; i < m->cap; i++) {
// expected-error@+1 {{'m->at[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    node *n = m->at[i];
    while (n) {
      node *next = n->next;
      size_t j = n->hash % cap;
      n->next = at[j];
      at[j] = n;
      n = next;
    }
    if (i == 3)
      continue;
    m->at[i] = NULL;
  }
}
unsigned reads(map *m, node * WEAVEC_OWNED * WEAVEC_COUNTED_BY(cap) at,
               size_t cap) {
  unsigned sum = 0;
  for (size_t i = 0; i < m->cap; i++) {
// expected-error@+1 {{'m->at[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    node *n = m->at[i];
    while (n) {
      node *next = n->next;
      size_t j = n->hash % cap;
      n->next = at[j];
      at[j] = n;
      n = next;
    }
    if (m->at[i])
      sum += m->at[i]->hash;
    m->at[i] = NULL;
  }
  return sum;
}
void other(map *m, node * WEAVEC_OWNED * WEAVEC_COUNTED_BY(cap) at,
           size_t cap) {
  for (size_t i = 0; i + 1 < m->cap; i++) {
// expected-error@+1 {{'m->at[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    node *n = m->at[i];
    while (n) {
      node *next = n->next;
      size_t j = n->hash % cap;
      n->next = at[j];
      at[j] = n;
      n = next;
    }
    m->at[i + 1] = NULL;
  }
}
void early(map *m, node * WEAVEC_OWNED * WEAVEC_COUNTED_BY(cap) at,
           size_t cap) {
  for (size_t i = 0; i < m->cap; i++) {
// expected-error@+1 {{'m->at[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    node *n = m->at[i];
    while (n) {
      node *next = n->next;
      if (next == n)
// expected-error@+1 {{returning while 'n' may still own its block [weavec-safe:owner-leak]}}
        return;
      size_t j = n->hash % cap;
      n->next = at[j];
      at[j] = n;
      n = next;
    }
    m->at[i] = NULL;
  }
}
