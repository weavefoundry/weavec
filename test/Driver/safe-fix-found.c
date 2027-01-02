// RFC 0061 amendment 6: `weavec fix` marks the parameter that a function finds
// its result below, where the caller changes what the result owns; and it reads
// what a function returns from its body as a safe compile does.
// RUN: rm -rf %t && mkdir -p %t && cp %s %t/f.c
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix f.c | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --input-file=%t/f.c
// RUN: %weavec_cc -O2 -fweavec-safe %t/f.c -o %t/f && %t/f | FileCheck %s --check-prefix=OUT
// FIX: errors before, 0 after
// RUN: %weavec_cc -O2 %s -o %t/before && %t/before | FileCheck %s --check-prefix=OUT
// OUT: {{^}}1 again none{{$}}
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct entry {
  char *key;
  char *value;
};
struct map {
  struct entry *entries;
  size_t count;
};

// (No caller changes what this one finds.)
// CHECK: static struct entry *map_find(struct map *m, const char *key)
static struct entry *map_find(struct map *m, const char *key) {
  for (size_t i = 0; i < m->count; i++)
    if (strcmp(m->entries[i].key, key) == 0)
      return &m->entries[i];
  return NULL;
}
// CHECK: static struct entry *map_add(struct map *m WEAVEC_LIFETIMEBOUND, const char *key)
static struct entry *map_add(struct map *m, const char *key) {
  struct entry *found = map_find(m, key);
  if (found)
    return found;
  struct entry *grown =
      realloc(m->entries, (m->count + 1) * sizeof *m->entries);
  if (!grown)
    return NULL;
  m->entries = grown;
  struct entry *added = &grown[m->count];
  added->key = strdup(key);
  added->value = NULL;
  if (!added->key)
    return NULL;
  m->count++;
  return added;
}
static void map_set(struct map *m, const char *key, const char *value) {
  struct entry *entry = map_add(m, key);
  if (!entry)
    abort();
  free(entry->value);
  entry->value = strdup(value);
}
// CHECK: static const char *map_get(struct map *m, const char *key,
// CHECK-NEXT: const char *otherwise)
static const char *map_get(struct map *m, const char *key,
                           const char *otherwise) {
  struct entry *entry = map_find(m, key);
  return entry && entry->value ? entry->value : otherwise;
}
static void map_free(struct map *m) {
  for (size_t i = 0; i < m->count; i++) {
    free(m->entries[i].key);
    free(m->entries[i].value);
  }
  free(m->entries);
  m->entries = NULL;
  m->count = 0;
}

int main(void) {
  struct map m = {0};
  map_set(&m, "a", "once");
  map_set(&m, "a", "again");
  printf("%zu %s %s\n", m.count, map_get(&m, "a", "none"),
         map_get(&m, "b", "none"));
  map_free(&m);
  return 0;
}
