// RFC 0043 amendment 105: a struct made to search with borrows what its
// owners' members hold.
//
// RUN: %weavec_cc -DACCEPT -fsyntax-only %s
// RUN: not %weavec_cc -fsyntax-only %s 2>&1 | FileCheck %s \
// RUN:   --implicit-check-not=error:
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

WEAVEC_SAFE_FILE

struct entry {
  char *WEAVEC_OWNED name;
  int size;
};
struct table {
  struct entry *WEAVEC_OWNED WEAVEC_COUNTED_BY(count) entries;
  size_t count;
};
static int by_name(const void *a, const void *b) {
  const struct entry *x = a, *y = b;
  return strcmp(x->name ? x->name : "", y->name ? y->name : "");
}
extern int known(const struct entry *e);

int find(const struct table *t, const char *name) {
  struct entry key = {.name = (char *)name};
  const struct entry *e =
      bsearch(&key, t->entries, t->count, sizeof(struct entry), by_name);
  return e ? e->size : -1;
}
int find_assigned(const struct table *t, char *name, int size) {
  struct entry key;
  memset(&key, 0, sizeof key);
  key.size = size;
  return known(&key) || !name;
}
int find_later(const struct table *t, char *name, int size) {
  struct entry key = {0};
  key.name = name;
  key.size = size;
  const struct entry *e =
      bsearch(&key, t->entries, t->count, sizeof(struct entry), by_name);
  return e && known(&key) && key.size == e->size;
}
int find_literal(void) {
  struct entry key = {"root", 1};
  return known(&key);
}

#ifndef ACCEPT
extern void take(struct entry *e);
extern void keep(const struct entry *WEAVEC_ESCAPES e);
// A function that may change it may release what it holds.
void given(char *name) {
  // CHECK: :[[#@LINE+1]]:31: error: {{.*}} is an owner and 'name' is borrowed for this call [weavec-safe:owner-source]
  struct entry key = {.name = name};
  take(&key);
  // CHECK: :[[#@LINE+1]]:1: error: 'key.name' goes out of scope while it may still own its block [weavec-safe:owner-leak]
}
// Its block is one that the function made.
int made(const char *name) {
  struct entry key = {.name = strdup(name)};
  int found = known(&key);
  // CHECK: :[[#@LINE+1]]:3: error: returning while 'key.name' may still own its block [weavec-safe:owner-leak]
  return found;
}
// The member is given up.
void freed(char *name) {
  struct entry key = {0};
  // CHECK: :[[#@LINE+1]]:14: error: {{.*}} is an owner and 'name' is borrowed for this call [weavec-safe:owner-source]
  key.name = name;
  free(key.name);
}
// What the table owns may go away.
int element(struct table *t) {
  struct entry key = {0};
  // CHECK: :[[#@LINE+1]]:14: error: {{.*}} [weavec-safe:owner-{{.*}}]
  key.name = t->entries[0].name;
  // CHECK: :[[#@LINE+1]]:3: error: returning while 'key.name' may still own its block [weavec-safe:owner-leak]
  return known(&key);
}
#endif
