// A table of values that are tagged unions: what 'cell_clear' releases and
// what 'table_take' leaves where it finds nothing, in another file, go on
// their declarations (RFC 0054, amendment 62).
// RUN: rm -rf %t && split-file %s %t
// RUN: %weavec_cc -O1 %t/cell.c %t/main.c %t/table.c -o %t/before && %t/before | FileCheck %s --check-prefix=OUT
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix . | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --input-file=%t/main.c --check-prefix=MAIN_C
// RUN: FileCheck %s --input-file=%t/table.h --check-prefix=TABLE_H
// RUN: %weavec_cc -O1 -fno-weavec %t/cell.c %t/main.c %t/table.c -o %t/plain && %t/plain | FileCheck %s --check-prefix=OUT
// RUN: %weavec_cc -O1 -fweavec-safe %t/cell.c %t/main.c %t/table.c -o %t/after && %t/after | FileCheck %s --check-prefix=OUT
// FIX: errors before, 0 after
// OUT: {{^}}equal 0{{$}}
// OUT-NEXT: {{^}}'k9'{{$}}
// OUT-NEXT: {{^}}none{{$}}
// OUT-NEXT: {{^}}[7, 'seven', [7, 'seven', 8]]{{$}}
// OUT-NEXT: {{^}}'eleven'{{$}}
// OUT-NEXT: {{^}}1 21: 264, 96 letters, 6 items{{$}}
// TABLE_H: } list WEAVEC_WHEN(LIST);
// TABLE_H-NEXT: } u WEAVEC_TAGGED_BY(type);
// TABLE_H: cell WEAVEC_OWNED_IF(return) *out
// TABLE_H: void cell_clear(cell *WEAVEC_DROPS c);
// MAIN_C-NOT: free(gone
//--- table.h
#ifndef TABLE_H
#define TABLE_H
#include <stdbool.h>
#include <stddef.h>
typedef struct cell {
  enum { EMPTY, INT, TEXT, LIST } type;
  union {
    long i;
    char *s;
    struct {
      struct cell *items;
      size_t n, cap;
    } list;
  } u;
} cell;
typedef struct table table;
typedef void (*visit_fn)(const char *name, const cell *c, void *context);
table *table_new(void);
void table_free(table *t);
bool table_put(table *t, const char *name, cell value);
const cell *table_get(const table *t, const char *name);
bool table_take(table *t, const char *name, cell *out);
bool table_rename(table *t, const char *from, const char *to);
size_t table_size(const table *t);
void table_each(const table *t, visit_fn visit, void *context);
cell cell_int(long i);
cell cell_text(const char *s);
cell cell_list(void);
bool cell_push(cell *list, cell value);
bool cell_copy(cell *out, const cell *from);
void cell_clear(cell *c);
bool cell_equal(const cell *a, const cell *b);
#endif
//--- cell.c
#include "table.h"
#include <stdlib.h>
#include <string.h>
cell cell_int(long i) { return (cell){.type = INT, .u.i = i}; }
cell cell_text(const char *s) {
  cell c = {.type = EMPTY};
  char *copy = strdup(s);
  if (copy) {
    c.type = TEXT;
    c.u.s = copy;
  }
  return c;
}
cell cell_list(void) { return (cell){.type = LIST}; }
bool cell_push(cell *list, cell value) {
  if (list->type != LIST) {
    cell_clear(&value);
    return false;
  }
  if (list->u.list.n == list->u.list.cap) {
    size_t cap = list->u.list.cap ? 2 * list->u.list.cap : 2;
    cell *items = realloc(list->u.list.items, cap * sizeof *items);
    if (!items) {
      cell_clear(&value);
      return false;
    }
    list->u.list.items = items;
    list->u.list.cap = cap;
  }
  list->u.list.items[list->u.list.n++] = value;
  return true;
}
bool cell_copy(cell *out, const cell *from) {
  switch (from->type) {
  case INT:
    *out = cell_int(from->u.i);
    return true;
  case TEXT:
    *out = cell_text(from->u.s);
    return out->type == TEXT;
  case LIST: {
    *out = cell_list();
    for (size_t i = 0; i < from->u.list.n; i++) {
      cell item;
      if (!cell_copy(&item, &from->u.list.items[i]) || !cell_push(out, item)) {
        cell_clear(out);
        return false;
      }
    }
    return true;
  }
  case EMPTY:
    break;
  }
  *out = (cell){.type = EMPTY};
  return true;
}
void cell_clear(cell *c) {
  if (c->type == TEXT)
    free(c->u.s);
  else if (c->type == LIST) {
    for (size_t i = 0; i < c->u.list.n; i++)
      cell_clear(&c->u.list.items[i]);
    free(c->u.list.items);
  }
  *c = (cell){.type = EMPTY};
}
bool cell_equal(const cell *a, const cell *b) {
  if (a->type != b->type)
    return false;
  if (a->type == INT)
    return a->u.i == b->u.i;
  if (a->type == TEXT)
    return strcmp(a->u.s, b->u.s) == 0;
  if (a->type == LIST) {
    if (a->u.list.n != b->u.list.n)
      return false;
    for (size_t i = 0; i < a->u.list.n; i++)
      if (!cell_equal(&a->u.list.items[i], &b->u.list.items[i]))
        return false;
  }
  return true;
}
//--- main.c
#include "table.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
struct total {
  long ints;
  size_t letters, items;
};
static void count(const char *name, const cell *c, void *context) {
  struct total *total = context;
  total->letters += strlen(name);
  if (c->type == INT)
    total->ints += c->u.i;
  else if (c->type == TEXT)
    total->letters += strlen(c->u.s);
  else if (c->type == LIST)
    for (size_t i = 0; i < c->u.list.n; i++) {
      total->items++;
      count("", &c->u.list.items[i], context);
    }
}
static void show(const cell *c) {
  if (!c)
    printf("none");
  else if (c->type == INT)
    printf("%ld", c->u.i);
  else if (c->type == TEXT)
    printf("'%s'", c->u.s);
  else if (c->type == LIST) {
    printf("[");
    for (size_t i = 0; i < c->u.list.n; i++) {
      if (i)
        printf(", ");
      show(&c->u.list.items[i]);
    }
    printf("]");
  }
}
int main(void) {
  table *t = table_new();
  if (!t)
    return 1;
  bool ok = true;
  char name[16];
  for (int i = 0; i < 40; i++) {
    snprintf(name, sizeof name, "k%d", i);
    ok = table_put(t, name, i % 3 ? cell_int(i) : cell_text(name)) && ok;
  }
  cell list = cell_list();
  ok = cell_push(&list, cell_int(7)) && cell_push(&list, cell_text("seven")) &&
       ok;
  cell twice = {0};
  ok = cell_copy(&twice, &list) && cell_push(&twice, cell_int(8)) && ok;
  printf("equal %d\n", cell_equal(&list, &twice));
  ok = cell_push(&list, twice) && ok;
  ok = table_put(t, "list", list) && ok;
  for (int i = 0; i < 40; i += 2) {
    cell gone;
    snprintf(name, sizeof name, "k%d", i);
    if (table_take(t, name, &gone))
      cell_clear(&gone);
  }
  ok = table_rename(t, "k9", "nine") && !table_rename(t, "k8", "eight") && ok;
  ok = table_put(t, "k11", cell_text("eleven")) && ok;
  show(table_get(t, "nine"));
  puts("");
  show(table_get(t, "k8"));
  puts("");
  show(table_get(t, "list"));
  puts("");
  show(table_get(t, "k11"));
  puts("");
  struct total total = {0};
  table_each(t, count, &total);
  printf("%d %zu: %ld, %zu letters, %zu items\n", ok, table_size(t), total.ints,
         total.letters, total.items);
  table_free(t);
  return 0;
}
//--- table.c
#include "table.h"
#include <stdlib.h>
#include <string.h>
typedef struct slot {
  char *name; /* null: free */
  cell value;
  unsigned hash;
} slot;
struct table {
  slot *slots;
  size_t used, size;
};
static unsigned hash_of(const char *s) {
  unsigned h = 2166136261u;
  for (; *s; s++)
    h = (h ^ (unsigned char)*s) * 16777619u;
  return h;
}
table *table_new(void) {
  table *t = malloc(sizeof *t);
  if (t) {
    t->size = 8;
    t->used = 0;
    t->slots = calloc(t->size, sizeof *t->slots);
    if (!t->slots) {
      free(t);
      t = NULL;
    }
  }
  return t;
}
void table_free(table *t) {
  if (!t)
    return;
  for (size_t i = 0; i < t->size; i++)
    if (t->slots[i].name) {
      free(t->slots[i].name);
      cell_clear(&t->slots[i].value);
    }
  free(t->slots);
  free(t);
}
static size_t find(const table *t, const char *name, unsigned hash) {
  size_t i = hash & (t->size - 1);
  while (t->slots[i].name &&
         (t->slots[i].hash != hash || strcmp(t->slots[i].name, name) != 0))
    i = (i + 1) & (t->size - 1);
  return i;
}
static bool grow(table *t) {
  size_t size = 2 * t->size;
  slot *slots = calloc(size, sizeof *slots);
  if (!slots)
    return false;
  for (size_t i = 0; i < t->size; i++) {
    if (!t->slots[i].name)
      continue;
    size_t j = t->slots[i].hash & (size - 1);
    while (slots[j].name)
      j = (j + 1) & (size - 1);
    slots[j] = t->slots[i];
  }
  free(t->slots);
  t->slots = slots;
  t->size = size;
  return true;
}
bool table_put(table *t, const char *name, cell value) {
  unsigned hash = hash_of(name);
  size_t i = find(t, name, hash);
  if (t->slots[i].name) {
    cell_clear(&t->slots[i].value);
    t->slots[i].value = value;
    return true;
  }
  if (4 * (t->used + 1) > 3 * t->size) {
    if (!grow(t)) {
      cell_clear(&value);
      return false;
    }
    i = find(t, name, hash);
  }
  char *copy = strdup(name);
  if (!copy) {
    cell_clear(&value);
    return false;
  }
  t->slots[i] = (slot){.name = copy, .value = value, .hash = hash};
  t->used++;
  return true;
}
const cell *table_get(const table *t, const char *name) {
  size_t i = find(t, name, hash_of(name));
  return t->slots[i].name ? &t->slots[i].value : NULL;
}
bool table_take(table *t, const char *name, cell *out) {
  size_t i = find(t, name, hash_of(name));
  if (!t->slots[i].name)
    return false;
  free(t->slots[i].name);
  *out = t->slots[i].value;
  t->used--;
  /* what follows moves back */
  size_t mask = t->size - 1;
  for (size_t j = (i + 1) & mask; t->slots[j].name; j = (j + 1) & mask) {
    size_t home = t->slots[j].hash & mask;
    if (((j - home) & mask) >= ((j - i) & mask)) {
      t->slots[i] = t->slots[j];
      i = j;
    }
  }
  t->slots[i] = (slot){0};
  return true;
}
bool table_rename(table *t, const char *from, const char *to) {
  cell value;
  return table_take(t, from, &value) && table_put(t, to, value);
}
size_t table_size(const table *t) { return t->used; }
void table_each(const table *t, visit_fn visit, void *context) {
  for (size_t i = 0; i < t->size; i++)
    if (t->slots[i].name)
      visit(t->slots[i].name, &t->slots[i].value, context);
}
