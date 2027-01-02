// Counted blocks that a snapshot, which is const, gives another owner: the
// function that counts one up says that it releases nothing (RFC 0043,
// amendment 370)
// RUN: rm -rf %t && split-file %s %t
// RUN: %weavec_cc -O1 %t/blob.c %t/main.c %t/snapshot.c %t/store.c -o %t/before && %t/before | FileCheck %s --check-prefix=OUT
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix . | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --input-file=%t/store.h --check-prefix=STORE_H
// RUN: %weavec_cc -O1 -fno-weavec %t/blob.c %t/main.c %t/snapshot.c %t/store.c -o %t/plain && %t/plain | FileCheck %s --check-prefix=OUT
// RUN: %weavec_cc -O1 -fweavec-safe %t/blob.c %t/main.c %t/snapshot.c %t/store.c -o %t/after && %t/after | FileCheck %s --check-prefix=OUT
// FIX: errors before, 0 after
// OUT: {{^}}a=uno (3){{$}}
// OUT-NEXT: {{^}}b is not there{{$}}
// OUT-NEXT: {{^}}c=drei (2){{$}}
// OUT-NEXT: ~c -b +d | 3 changes, 3 in 11 bytes, 1{{$}}
// OUT-NEXT: {{^}}0 changes, 3 in 11 bytes, 1{{$}}
// OUT-NEXT: {{^}}b=two (3){{$}}
// OUT-NEXT: {{^}}c=three (2){{$}}
// OUT-NEXT: {{^}}held two (1){{$}}
// STORE_H: int WEAVEC_REFCOUNT refs;
// STORE_H: blob *WEAVEC_OWNED blob_ref(blob *WEAVEC_PRESERVES b);
//--- store.h
#ifndef STORE_H
#define STORE_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
/* Blobs by name with versions, and snapshots that keep what they saw. */
typedef struct blob {
  int refs;
  size_t size;
  unsigned char *bytes;
} blob;
typedef struct entry {
  char *name;
  blob *data;
  int version;
  struct entry *next;
} entry;
typedef struct store {
  entry *first;
  size_t count, bytes;
} store;
typedef struct snapshot {
  size_t n;
  struct {
    char *name;
    blob *data;
    int version;
  } *items;
} snapshot;
blob *blob_new(const void *bytes, size_t size);
blob *blob_ref(blob *b);
void blob_unref(blob *b);
void store_init(store *s);
bool store_set(store *s, const char *name, const void *bytes, size_t size);
blob *store_get(store *s, const char *name);
bool store_drop(store *s, const char *name);
void store_clear(store *s);
snapshot *snapshot_take(const store *s);
bool snapshot_restore(const snapshot *from, store *s);
int snapshot_diff(const snapshot *a, const store *s,
                  void (*tell)(void *context, char what, const char *name),
                  void *context);
void snapshot_free(snapshot *s);
#endif
//--- blob.c
#include "store.h"
#include <stdlib.h>
#include <string.h>
blob *blob_new(const void *bytes, size_t size) {
  blob *b = malloc(sizeof *b);
  if (!b)
    return NULL;
  b->refs = 1;
  b->size = size;
  b->bytes = malloc(size ? size : 1);
  if (!b->bytes) {
    free(b);
    return NULL;
  }
  memcpy(b->bytes, bytes, size);
  return b;
}
blob *blob_ref(blob *b) {
  if (b)
    b->refs++;
  return b;
}
void blob_unref(blob *b) {
  if (!b || --b->refs > 0)
    return;
  free(b->bytes);
  free(b);
}
//--- main.c
#include "store.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static void tell(void *context, char what, const char *name) {
  int *n = context;
  printf("%s%c%s", (*n)++ ? " " : "", what, name);
}
static bool put(store *s, const char *name, const char *text) {
  return store_set(s, name, text, strlen(text));
}
static void show(store *s, const char *name) {
  blob *b = store_get(s, name);
  if (b)
    printf("%s=%.*s (%d)\n", name, (int)b->size, (const char *)b->bytes,
           b->refs);
  else
    printf("%s is not there\n", name);
  blob_unref(b);
}
int main(void) {
  store s;
  store_init(&s);
  bool ok = put(&s, "a", "one") && put(&s, "b", "two") &&
            put(&s, "c", "three") && put(&s, "a", "uno");
  snapshot *before = snapshot_take(&s);
  if (!before || !ok) {
    snapshot_free(before);
    store_clear(&s);
    return 1;
  }
  show(&s, "a");
  blob *held = store_get(&s, "b");
  ok = store_drop(&s, "b") && !store_drop(&s, "b") && put(&s, "c", "drei") &&
       put(&s, "d", "four");
  show(&s, "b");
  show(&s, "c");
  int n = 0;
  int changes = snapshot_diff(before, &s, tell, &n);
  printf(" | %d changes, %zu in %zu bytes, %d\n", changes, s.count, s.bytes,
         ok);
  ok = snapshot_restore(before, &s);
  n = 0;
  changes = snapshot_diff(before, &s, tell, &n);
  printf("%d changes, %zu in %zu bytes, %d\n", changes, s.count, s.bytes, ok);
  snapshot_free(before);
  show(&s, "b");
  show(&s, "c");
  store_clear(&s);
  if (held)
    printf("held %.*s (%d)\n", (int)held->size, (const char *)held->bytes,
           held->refs);
  blob_unref(held);
  return 0;
}
//--- snapshot.c
#include "store.h"
#include <stdlib.h>
#include <string.h>
snapshot *snapshot_take(const store *s) {
  snapshot *made = calloc(1, sizeof *made);
  if (!made)
    return NULL;
  made->items = calloc(s->count ? s->count : 1, sizeof *made->items);
  if (!made->items) {
    free(made);
    return NULL;
  }
  for (const entry *e = s->first; e; e = e->next) {
    char *name = strdup(e->name);
    if (!name) {
      snapshot_free(made);
      return NULL;
    }
    made->items[made->n].name = name;
    made->items[made->n].data = blob_ref(e->data);
    made->items[made->n].version = e->version;
    made->n++;
  }
  return made;
}
bool snapshot_restore(const snapshot *from, store *s) {
  store made;
  store_init(&made);
  for (size_t i = from->n; i-- > 0;) {
    entry *e = calloc(1, sizeof *e);
    if (e)
      e->name = strdup(from->items[i].name);
    if (!e || !e->name) {
      free(e);
      store_clear(&made);
      return false;
    }
    e->data = blob_ref(from->items[i].data);
    e->version = from->items[i].version;
    e->next = made.first;
    made.first = e;
    made.count++;
    made.bytes += e->data->size;
  }
  store_clear(s);
  *s = made;
  return true;
}
int snapshot_diff(const snapshot *a, const store *s,
                  void (*tell)(void *context, char what, const char *name),
                  void *context) {
  int changes = 0;
  for (size_t i = 0; i < a->n; i++) {
    const entry *e = s->first;
    while (e && strcmp(e->name, a->items[i].name) != 0)
      e = e->next;
    if (!e || e->data != a->items[i].data) {
      tell(context, e ? '~' : '-', a->items[i].name);
      changes++;
    }
  }
  for (const entry *e = s->first; e; e = e->next) {
    bool known = false;
    for (size_t i = 0; i < a->n && !known; i++)
      known = strcmp(a->items[i].name, e->name) == 0;
    if (!known) {
      tell(context, '+', e->name);
      changes++;
    }
  }
  return changes;
}
void snapshot_free(snapshot *s) {
  if (!s)
    return;
  for (size_t i = 0; i < s->n; i++) {
    free(s->items[i].name);
    blob_unref(s->items[i].data);
  }
  free(s->items);
  free(s);
}
//--- store.c
#include "store.h"
#include <stdlib.h>
#include <string.h>
void store_init(store *s) {
  s->first = NULL;
  s->count = s->bytes = 0;
}
static entry *find(const store *s, const char *name) {
  entry *e = s->first;
  while (e && strcmp(e->name, name) != 0)
    e = e->next;
  return e;
}
static void entry_free(entry *e) {
  blob_unref(e->data);
  free(e->name);
  free(e);
}
bool store_set(store *s, const char *name, const void *bytes, size_t size) {
  blob *b = blob_new(bytes, size);
  if (!b)
    return false;
  entry *e = find(s, name);
  if (e) {
    s->bytes -= e->data->size;
    blob_unref(e->data);
    e->data = b;
    e->version++;
  } else {
    e = calloc(1, sizeof *e);
    if (!e || !(e->name = strdup(name))) {
      free(e);
      blob_unref(b);
      return false;
    }
    e->data = b;
    e->version = 1;
    e->next = s->first;
    s->first = e;
    s->count++;
  }
  s->bytes += size;
  return true;
}
blob *store_get(store *s, const char *name) {
  entry *e = find(s, name);
  return e ? blob_ref(e->data) : NULL;
}
bool store_drop(store *s, const char *name) {
  entry **at = &s->first;
  while (*at && strcmp((*at)->name, name) != 0)
    at = &(*at)->next;
  entry *e = *at;
  if (!e)
    return false;
  *at = e->next;
  s->bytes -= e->data->size;
  s->count--;
  entry_free(e);
  return true;
}
void store_clear(store *s) {
  for (entry *e = s->first, *next; e; e = next) {
    next = e->next;
    entry_free(e);
  }
  store_init(s);
}
