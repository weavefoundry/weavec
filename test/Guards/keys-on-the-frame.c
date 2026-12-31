// RFC 0043 amendment 285: keys and rows on the frame that borrow what their
// owners' members hold, in every mode.
// RUN: %weavec_cc -std=gnu17 -O2 %s -o %t && env WEAVEC_RT_LEAKS=1 %t | FileCheck %s
// RUN: %weavec_cc -std=gnu17 -O0 %s -o %t && env WEAVEC_RT_LEAKS=1 %t | FileCheck %s
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe-checks=full %s -o %t && env WEAVEC_RT_LEAKS=1 %t | FileCheck %s
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-checks=verify %s -o %t && env WEAVEC_RT_LEAKS=1 %t | FileCheck %s
// CHECK: {{^}}3 7 9 7 12{{$}}
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
WEAVEC_SAFE_FILE
enum type { T_INT, T_TEXT };
struct value {
  enum type type;
  union {
    long i WEAVEC_WHEN(T_INT);
    char *WEAVEC_OWNED s WEAVEC_WHEN(T_TEXT);
  } as WEAVEC_TAGGED_BY(type);
};
struct row {
  struct value cells[2];
};
struct table {
  struct row *WEAVEC_OWNED WEAVEC_COUNTED_BY(count) rows;
  size_t count;
};
static struct value copied(const struct value *v) {
  if (v->type == T_TEXT) {
    char *s = strdup(v->as.s);
    if (!s)
      abort();
    return (struct value){T_TEXT, {.s = s}};
  }
  return (struct value){T_INT, {.i = v->as.i}};
}
static void add(struct table *t,
                const struct value *WEAVEC_COUNTED_BY(2) cells) {
  struct row *rows = realloc(t->rows, (t->count + 1) * sizeof *rows);
  if (!rows)
    abort();
  t->rows = rows;
  t->count++;
  t->rows[t->count - 1] = (struct row){{copied(&cells[0]), copied(&cells[1])}};
}
static int same(const struct value *a, const struct value *b) {
  if (a->type != b->type)
    return 0;
  switch (a->type) {
  case T_INT:
    return a->as.i == b->as.i;
  case T_TEXT:
    return strcmp(a->as.s, b->as.s) == 0;
  }
  return 0;
}
static int find(const struct table *t, int column, const struct value *key) {
  for (size_t i = 0; i < t->count; i++)
    if (same(&t->rows[i].cells[column], key))
      return (int)i;
  return -1;
}
static void clear(struct table *t) {
  for (size_t i = 0; i < t->count; i++)
    for (int k = 0; k < 2; k++)
      if (t->rows[i].cells[k].type == T_TEXT)
        free(t->rows[i].cells[k].as.s);
  free(t->rows);
  t->rows = NULL;
  t->count = 0;
}
static int lookup(const struct table *t, char *name) {
  struct value key = {T_TEXT, {.s = name}};
  return find(t, 1, &key);
}
static int lookup_later(const struct table *t, char *name) {
  struct value key = {0};
  key.type = T_TEXT;
  key.as.s = name;
  return find(t, 1, &key);
}
int main(void) {
  struct table t = {0};
  for (int i = 0; i < 40; i++) {
    char name[16];
    snprintf(name, sizeof name, "n%d", i);
    struct value cells[2] = {{T_INT, {.i = i}}, {T_TEXT, {.s = name}}};
    if (i == 3)
      cells[0].as.i = 30;
    add(&t, cells);
  }
  char seven[] = "n7";
  struct value keys[] = {
      {T_INT, {.i = 30}}, {T_TEXT, {.s = seven}}, {T_TEXT, {.s = "n9"}}};
  printf("%d %d %d %d %d\n", find(&t, 0, &keys[0]), find(&t, 1, keys + 1),
         find(&t, 1, &keys[2]), lookup(&t, seven), lookup_later(&t, "n12"));
  clear(&t);
  return 0;
}
