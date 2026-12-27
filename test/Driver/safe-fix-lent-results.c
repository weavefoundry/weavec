// RFC 0043 amendment 192: a function that a header declares, and that returns a
// pointer into what its parameter owns, says so in its declaration. Without it
// a caller in another file could use the pointer after the block is gone, and
// nothing told it when it compiled.
// RUN: rm -rf %t && split-file %s %t
// RUN: not %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -fno-caret-diagnostics %t/table.c 2>&1 | FileCheck %s --implicit-check-not=error:
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe %t/use.c
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix table.c use.c -- -std=gnu17 -fweavec-safe | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --check-prefix=HEADER < %t/table.h
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe %t/table.c
// RUN: not %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -fno-caret-diagnostics %t/use.c 2>&1 | FileCheck %s --check-prefix=USE --implicit-check-not=error:
// CHECK: table.c:{{[0-9:]+}}: error: what is returned points into what 't' owns, which the declaration of 'table_find' does not show [weavec-safe:escape]
// CHECK: table.h:{{[0-9:]+}}: note: fix (likely): declare it 'struct table *t WEAVEC_LIFETIMEBOUND', and at {{.*}}table.c:{{[0-9:]+}}; a return of 'table_find' is below 't'
// CHECK: error: what is returned points into what 't' owns, which the declaration of 'table_name' does not show [weavec-safe:escape]
// FIX: 4 edits in 2 files
// HEADER: struct entry *table_find(struct table *t WEAVEC_LIFETIMEBOUND, int value);
// HEADER: table_name(const struct table *t WEAVEC_LIFETIMEBOUND);
// HEADER: struct table *table_same(struct table *t WEAVEC_LIFETIMEBOUND);
// HEADER: table_label(const struct table *t);
// USE: error: 'e' was taken from 't' before the call to 'table_add'
// USE: error: 'name' points into what 't' owned
//--- table.h
#pragma once
#include <weavec.h>
struct entry { int value; };
struct table;
struct table *WEAVEC_OWNED table_new(void);
void table_add(struct table *t, int value);
void table_free(struct table *WEAVEC_OWNED t);
struct entry *table_find(struct table *t, int value);
const char *WEAVEC_NULL_TERMINATED table_name(const struct table *t);
struct table *table_same(struct table *t WEAVEC_LIFETIMEBOUND);
const char *WEAVEC_NULL_TERMINATED table_label(const struct table *t);
//--- table.c
#include "table.h"
#include <stdlib.h>
#include <string.h>
struct table {
  struct entry *WEAVEC_OWNED WEAVEC_COUNTED_BY(capacity) entries;
  size_t capacity, count;
  char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED name;
  const char *WEAVEC_NULL_TERMINATED label;
};
struct table *WEAVEC_OWNED table_new(void) {
  struct table *t = calloc(1, sizeof *t);
  if (t)
    t->name = strdup("t");
  return t;
}
void table_add(struct table *t, int value) {
  if (t->count == t->capacity) {
    size_t capacity = t->capacity ? 2 * t->capacity : 4;
    struct entry *grown = realloc(t->entries, capacity * sizeof *grown);
    if (!grown)
      abort();
    t->entries = grown;
    t->capacity = capacity;
  }
  t->entries[t->count++].value = value;
}
void table_free(struct table *WEAVEC_OWNED t) {
  if (!t)
    return;
  free(t->entries);
  free(t->name);
  free(t);
}
struct entry *table_find(struct table *t, int value) {
  for (size_t i = 0; i < t->count; i++)
    if (t->entries[i].value == value)
      return &t->entries[i];
  return NULL;
}
const char *WEAVEC_NULL_TERMINATED table_name(const struct table *t) {
  return t->name ? t->name : "(none)";
}
// (The parameter itself was always asked for.)
struct table *table_same(struct table *t) { return t; }
// (A reference: the table does not own it.)
const char *WEAVEC_NULL_TERMINATED table_label(const struct table *t) {
  return t->label;
}
// (Only this file calls it, and sees its body.)
struct entry *first(struct table *t) { return t->count ? t->entries : NULL; }
//--- use.c
#include "table.h"
#include <stdio.h>
int main(void) {
  struct table *t = table_new();
  if (!t)
    return 1;
  table_add(t, 1);
  struct entry *e = table_find(t, 1);
  for (int i = 0; i < 10; i++)
    table_add(t, i);
  if (e)
    printf("%d\n", e->value);
  const char *name = table_name(t);
  const char *label = table_label(t);
  table_free(t);
  puts(name);
  if (label)
    puts(label);
  return 0;
}
