// RFC 0061 amendment 86: a table finds what one file releases and another
// only reads. That the first releases it does not make the result an owner
// for both: 'ids_type' would free an element that the table still has.
// RUN: rm -rf %t && split-file %s %t
// RUN: %weavec_cc -O1 %t/ids.c %t/main.c %t/names.c %t/table.c -o %t/before && %t/before | FileCheck %s --check-prefix=OUT
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix . | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --input-file=%t/ids.c --check-prefix=IDS_C
// RUN: FileCheck %s --input-file=%t/names.c --check-prefix=NAMES_C
// RUN: FileCheck %s --input-file=%t/table.h --check-prefix=TABLE_H
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache not %weavec check . | FileCheck %s --check-prefix=CHECK-AFTER
// RUN: %weavec_cc -O1 -fno-weavec %t/ids.c %t/main.c %t/names.c %t/table.c -o %t/plain && %t/plain | FileCheck %s --check-prefix=OUT
// FIX: errors before, 5 after
// CHECK-AFTER: argument 1 of 'drop' is an owner and 'found' is a borrow, not an owner
// CHECK-AFTER: choice: other callers of 'table_look' only look at what it returns
//
// OUT: {{^}}11 21 30 -1{{$}}
// OUT-NEXT: {{^}}1{{$}}
// TABLE_H: void *table_insert(struct table *t, const void *WEAVEC_ESCAPES entry);
// TABLE_H: void *table_look(const struct table *t, const void *entry);
// IDS_C: static struct id *look(int number) {
// IDS_C: return p ? p->type : -1;
// NAMES_C: static void drop(struct name *WEAVEC_OWNED name) {
//--- table.h
#ifndef TABLE_H
#define TABLE_H
struct table;
struct table *table_make(int (*same)(const void *, const void *),
                         void (*drop)(void *));
void *table_insert(struct table *t, const void *entry);
void *table_look(const struct table *t, const void *entry);
void *table_remove(struct table *t, const void *entry);
void table_free(struct table *t);
void ids_start(void);
void ids_end(void);
void ids_add(int number, int type);
int ids_type(int number);
void ids_set(int number, int type);
void names_add(const char *name);
void names_drop(const char *name);
int names_count(void);
#endif
//--- ids.c
#include "table.h"

#include <stdlib.h>

struct id {
  int number;
  int type;
};

static struct table *ids;

static int same(const void *a, const void *b) {
  const struct id *x = a;
  const struct id *y = b;
  return x->number == y->number;
}

void ids_start(void) { ids = table_make(same, free); }

void ids_end(void) { table_free(ids); }

static struct id *insert(int number, int type) {
  static struct id *next;
  struct id *p;
  if (!next)
    next = malloc(sizeof *next);
  if (!next)
    abort();
  next->number = number;
  p = table_insert(ids, next);
  if (!p)
    abort();
  if (p == next)
    next = NULL;
  p->type = type;
  return p;
}

static struct id *look(int number) {
  struct id key;
  key.number = number;
  key.type = 0;
  return table_look(ids, &key);
}

void ids_add(int number, int type) { insert(number, type); }

int ids_type(int number) {
  struct id *p = look(number);
  return p ? p->type : -1;
}

void ids_set(int number, int type) {
  struct id *p = look(number);
  if (!p)
    p = insert(number, 0);
  p->type = type;
}
//--- main.c
#include "table.h"

#include <stdio.h>

int main(void) {
  ids_start();
  ids_add(1, 10);
  ids_add(2, 20);
  ids_add(1, 11);
  ids_set(3, 30);
  ids_set(2, 21);
  printf("%d %d %d %d\n", ids_type(1), ids_type(2), ids_type(3), ids_type(4));
  names_add("one");
  names_add("two");
  names_drop("one");
  printf("%d\n", names_count());
  ids_end();
  return 0;
}
//--- names.c
#include "table.h"

#include <stdlib.h>
#include <string.h>

struct name {
  char text[16];
};

static struct table *names;
static int count;

static int same(const void *a, const void *b) {
  const struct name *x = a;
  const struct name *y = b;
  return strcmp(x->text, y->text) == 0;
}

static void drop(struct name *name) {
  table_remove(names, name);
  count--;
  free(name);
}

void names_add(const char *text) {
  struct name *name;
  if (!names)
    names = table_make(same, NULL);
  name = calloc(1, sizeof *name);
  if (!name)
    abort();
  strncpy(name->text, text, sizeof name->text - 1);
  count++;
  if (table_insert(names, name) != name)
    abort();
}

void names_drop(const char *text) {
  struct name key;
  struct name *found;
  memset(&key, 0, sizeof key);
  strncpy(key.text, text, sizeof key.text - 1);
  found = table_look(names, &key);
  if (found)
    drop(found);
}

int names_count(void) { return count; }
//--- table.c
#include "table.h"

#include <stdlib.h>

struct entry {
  void *data;
  struct entry *next;
};

struct table {
  struct entry *first;
  int (*same)(const void *, const void *);
  void (*drop)(void *);
};

struct table *table_make(int (*same)(const void *, const void *),
                         void (*drop)(void *)) {
  struct table *t = malloc(sizeof *t);
  if (!t)
    abort();
  t->first = NULL;
  t->same = same;
  t->drop = drop;
  return t;
}

void *table_look(const struct table *t, const void *entry) {
  const struct entry *e;
  for (e = t->first; e; e = e->next)
    if (entry == e->data || t->same(entry, e->data))
      return e->data;
  return NULL;
}

void *table_insert(struct table *t, const void *entry) {
  void *there = table_look(t, entry);
  struct entry *e;
  if (there)
    return there;
  e = malloc(sizeof *e);
  if (!e)
    return NULL;
  e->data = (void *)entry;
  e->next = t->first;
  t->first = e;
  return (void *)entry;
}

void *table_remove(struct table *t, const void *entry) {
  struct entry **at = &t->first;
  while (*at) {
    struct entry *e = *at;
    if (e->data == entry) {
      *at = e->next;
      free(e);
      return (void *)entry;
    }
    at = &e->next;
  }
  return NULL;
}

void table_free(struct table *t) {
  while (t->first) {
    struct entry *e = t->first;
    t->first = e->next;
    if (t->drop)
      t->drop(e->data);
    free(e);
  }
  free(t);
}
