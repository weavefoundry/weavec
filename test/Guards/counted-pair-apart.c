// A pointer and its count that a block sets apart, where what stands between
// them cannot tell (RFC 0042, amendment 51): the program does what it says.
// RUN: %weavec_cc -O0 -g -fweavec-safe %s -o %t0 && %t0 | FileCheck %s
// RUN: %weavec_cc -O2 -g -fweavec-safe %s -o %t2 && %t2 | FileCheck %s
// RUN: %weavec_cc -O2 -g -fweavec-safe -fweavec-safe-checks=full %s -o %tf && %tf | FileCheck %s
// CHECK: 1 2 b {{.*}} 0
// CHECK-NEXT: 4
// CHECK-NEXT: 9
// CHECK-NEXT: 3
// CHECK-NEXT: x 7
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
typedef struct item {
  char *WEAVEC_OWNED name;
  int w;
} item;
typedef struct items {
  item *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) at;
  size_t n, cap;
} items;
typedef struct table {
  char *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) keys;
  int *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) values;
  size_t n, cap;
} table;
static void grow(items *v) {
  size_t cap = v->cap ? v->cap * 2 : 2;
  item *at = realloc(v->at, cap * sizeof *at);
  if (!at)
    abort();
  v->at = at;
  memset(v->at + v->n, 0, (cap - v->n) * sizeof *at);
  v->cap = cap;
}
static void grow_from(items *v) {
  size_t cap = v->cap * 2 + 2;
  item *at = realloc(v->at, cap * sizeof *at);
  if (!at)
    abort();
  v->at = at;
  for (size_t i = v->cap; i < cap; i++)
    at[i] = (item){0};
  v->cap = cap;
}
// A smaller block than the one before: the two are compared as one.
static void take(items *to, items *from) {
  for (size_t i = 0; i < to->n; i++)
    free(to->at[i].name);
  free(to->at);
  to->at = from->at;
  to->n = from->n;
  from->at = NULL;
  from->n = 0;
  to->cap = from->cap;
  from->cap = 0;
}
static void rehash(table *t, size_t cap) {
  char *WEAVEC_OWNED *keys = calloc(cap, sizeof *keys);
  int *values = calloc(cap, sizeof *values);
  if (!keys || !values)
    abort();
  for (size_t i = 0; i < t->cap; i++) {
    char *key = t->keys[i];
    if (key) {
      size_t j = (size_t)key[0] % cap;
      while (keys[j])
        j = (j + 1) % cap;
      keys[j] = key;
      values[j] = t->values[i];
    }
    t->keys[i] = NULL;
  }
  free(t->keys);
  free(t->values);
  t->cap = cap;
  printf("%zu\n", cap);
  t->keys = keys;
  t->values = values;
}
static void add(items *v, const char *name, bool from) {
  if (v->n == v->cap) {
    if (from)
      grow_from(v);
    else
      grow(v);
  }
  v->at[v->n].name = strdup(name);
  v->at[v->n++].w = 1;
}
int main(void) {
  items a = {0}, b = {0};
  for (int i = 0; i < 20; i++)
    add(&a, "a", i & 1);
  add(&b, "b", false);
  take(&a, &b);
  printf("%zu %zu %s %p %zu\n", a.n, a.cap, a.at[0].name, (void *)b.at, b.cap);
  take(&b, &a);
  take(&a, &b);
  for (size_t i = 0; i < a.n; i++)
    free(a.at[i].name);
  free(a.at);
  table t = {0};
  rehash(&t, 4);
  t.keys[1] = strdup("x");
  t.values[1] = 7;
  rehash(&t, 9);
  rehash(&t, 3);
  for (size_t i = 0; i < t.cap; i++) {
    if (t.keys[i])
      printf("%s %d\n", t.keys[i], t.values[i]);
    free(t.keys[i]);
  }
  free(t.keys);
  free(t.values);
}
