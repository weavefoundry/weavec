// RFC 0061 amendments 78 and 82, RFC 0063 amendment 11: a function that
// other files see hands its parameter to a static one, which takes the
// block only if it succeeds. The caller releases it where that fails, so
// that no release is written there: 'WEAVEC_OWNED_IF' says what the program
// does. The table's keys point to const, and a helper that takes any
// pointer releases them.
// RUN: rm -rf %t && split-file %s %t
// RUN: %weavec_cc -O1 %t/main.c %t/table.c -o %t/before && %t/before | FileCheck %s --check-prefix=OUT
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix . | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --input-file=%t/table.c --check-prefix=TABLE_C
// RUN: FileCheck %s --input-file=%t/table.h --check-prefix=TABLE_H
// RUN: %weavec_cc -O1 -fno-weavec %t/main.c %t/table.c -o %t/plain && %t/plain | FileCheck %s --check-prefix=OUT
// RUN: %weavec_cc -O1 -fweavec-safe %t/main.c %t/table.c -o %t/after && %t/after | FileCheck %s --check-prefix=OUT
// FIX: errors before, 0 after
// OUT: {{^}}3 of 3, 2 refused: one two three{{$}}
// TABLE_H: const char *WEAVEC_OWNED *WEAVEC_OWNED keys;
// TABLE_H: bool table_add(struct table *t, char *WEAVEC_OWNED_IF(return) key);
// TABLE_C: static bool put(struct table *t, char *WEAVEC_OWNED key) {
// TABLE_C-NOT: free(key)
// TABLE_C: bool table_add(struct table *t, char *WEAVEC_OWNED_IF(return) key) {
//--- table.h
#include <stdbool.h>
struct table { const char **keys; int count, cap; };
void table_init(struct table *t, int cap);
bool table_add(struct table *t, char *key);
void table_clear(struct table *t);
//--- main.c
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "table.h"
static int add_all(struct table *t, const char *words) {
  int refused = 0;
  while (*words) {
    size_t n = strcspn(words, " ");
    char *key = malloc(n + 1);
    if (!key) abort();
    memcpy(key, words, n);
    key[n] = 0;
    if (!table_add(t, key)) {
      refused++;
      free(key);
    }
    words += n;
    words += strspn(words, " ");
  }
  return refused;
}
int main(void) {
  struct table t;
  table_init(&t, 3);
  int refused = add_all(&t, "one two one three four");
  printf("%d of %d, %d refused:", t.count, t.cap, refused);
  for (int i = 0; i < t.count; i++) printf(" %s", t.keys[i]);
  printf("\n");
  table_clear(&t);
}
//--- table.c
#include <stdlib.h>
#include <string.h>
#include "table.h"
// Releases and clears in one statement.
static void *release(const void *p) {
  free((void *)p);
  return NULL;
}
void table_init(struct table *t, int cap) {
  t->keys = calloc(cap, sizeof *t->keys);
  if (!t->keys) abort();
  t->count = 0;
  t->cap = cap;
}
static bool put(struct table *t, char *key) {
  if (t->count == t->cap) return false;
  for (int i = 0; i < t->count; i++)
    if (strcmp(t->keys[i], key) == 0) return false;
  t->keys[t->count++] = key;
  return true;
}
// Where it fails, the key stays with the caller.
bool table_add(struct table *t, char *key) {
  if (!key[0]) return false;
  return put(t, key);
}
void table_clear(struct table *t) {
  for (int i = 0; i < t->count; i++)
    t->keys[i] = release(t->keys[i]);
  t->keys = release(t->keys);
  t->count = 0;
}
