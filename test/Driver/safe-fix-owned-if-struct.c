// RFC 0063 amendment 9: the fixer writes with which results a function takes
// what a struct that is passed by value owns.
// RUN: rm -rf %t && split-file %s %t
// RUN: cd %t && %weavec fix list.c main.c -- | FileCheck %s
// RUN: FileCheck %s --check-prefix=HEADER < %t/list.h
// RUN: FileCheck %s --check-prefix=LIST < %t/list.c
// RUN: FileCheck %s --check-prefix=MAIN < %t/main.c
// RUN: cd %t && %weavec_cc list.c main.c -o x && ./x | FileCheck %s --check-prefix=RAN
// CHECK: 0 after
// HEADER: bool list_push(struct list *l, struct item WEAVEC_OWNED_IF(return) it);
// LIST: bool list_push(struct list *l, struct item WEAVEC_OWNED_IF(return) it) {
// MAIN: if (!list_push(l, it)) { free(it.name); return false; }
// RAN: 9 x

//--- list.h
#ifndef LIST_H
#define LIST_H
#include <stdbool.h>
struct item { int id; char *name; };
struct list { struct item *items; int count, capacity; };
bool list_push(struct list *l, struct item it);
void list_free(struct list *l);
#endif
//--- list.c
#include "list.h"
#include <stdlib.h>
bool list_push(struct list *l, struct item it) {
  if (l->count == l->capacity) {
    int capacity = l->capacity ? l->capacity * 2 : 4;
    struct item *items = realloc(l->items, (size_t)capacity * sizeof *items);
    if (!items) return false;
    l->items = items;
    l->capacity = capacity;
  }
  l->items[l->count++] = it;
  return true;
}
void list_free(struct list *l) {
  for (int i = 0; i < l->count; i++) free(l->items[i].name);
  free(l->items);
  *l = (struct list){0};
}
//--- main.c
#include "list.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static bool add(struct list *l, int id, const char *name) {
  struct item it = {.id = id, .name = strdup(name)};
  if (!it.name) return false;
  if (!list_push(l, it)) { free(it.name); return false; }
  return true;
}
int main(void) {
  struct list l = {0};
  for (int i = 0; i < 9; i++) if (!add(&l, i, "x")) { list_free(&l); return 1; }
  printf("%d %s\n", l.count, l.items[8].name);
  list_free(&l);
  return 0;
}
