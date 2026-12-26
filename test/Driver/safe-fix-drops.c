// RFC 0061 amendment 18: a function that releases what a struct owns by giving
// a member of it to a function of another file: both say WEAVEC_DROPS.
// RUN: rm -rf %t && split-file %s %t
// RUN: cd %t && %weavec fix . -- -std=gnu11 | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --check-prefix=NAMES < %t/names.h
// RUN: FileCheck %s --check-prefix=TABLE < %t/table.h
// RUN: cd %t && %weavec check . -- -std=gnu11 | FileCheck %s --check-prefix=CHECK
// FIX: weavec: fix: nothing is left
// NAMES: void names_free(struct names *WEAVEC_DROPS n);
// TABLE: void table_free(struct table *WEAVEC_DROPS t);
// CHECK: weavec: no errors
//--- names.h
#ifndef NAMES_H
#define NAMES_H
#include <stddef.h>
struct name {
  struct name *next;
  char text[32];
};
struct names {
  struct name *first;
};
int names_add(struct names *n, const char *text);
void names_free(struct names *n);
#endif
//--- names.c
#include "names.h"
#include <stdio.h>
#include <stdlib.h>
int names_add(struct names *n, const char *text) {
  struct name *made = calloc(1, sizeof *made);
  if (!made)
    return -1;
  snprintf(made->text, sizeof made->text, "%s", text);
  made->next = n->first;
  n->first = made;
  return 0;
}
void names_free(struct names *n) {
  struct name *at = n->first;
  while (at) {
    struct name *next = at->next;
    free(at);
    at = next;
  }
  n->first = NULL;
}
//--- table.h
#ifndef TABLE_H
#define TABLE_H
#include "names.h"
struct table {
  struct names names;
  int *values;
  size_t count;
};
int table_add(struct table *t, const char *name, int value);
void table_free(struct table *t);
#endif
//--- table.c
#include "table.h"
#include <stdlib.h>
int table_add(struct table *t, const char *name, int value) {
  int *grown = realloc(t->values, (t->count + 1) * sizeof *grown);
  if (!grown)
    return -1;
  t->values = grown;
  t->values[t->count++] = value;
  return names_add(&t->names, name);
}
void table_free(struct table *t) {
  free(t->values);
  t->values = NULL;
  t->count = 0;
  names_free(&t->names);
}
//--- main.c
#include "table.h"
#include <stdio.h>
int main(void) {
  struct table t = {0};
  if (table_add(&t, "one", 1) == 0)
    printf("%s %d\n", t.names.first->text, t.values[0]);
  table_free(&t);
  return 0;
}
