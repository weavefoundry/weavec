// RFC 0043, amendment 294: what a call does with two elements that a test told
// apart, in each mode.
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe %s -o %t && env WEAVEC_RT_LEAKS=1 %t | FileCheck %s
// RUN: %weavec_cc -std=gnu17 -O0 -fweavec-safe %s -o %t && env WEAVEC_RT_LEAKS=1 %t | FileCheck %s
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t && env WEAVEC_RT_LEAKS=1 %t | FileCheck %s
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct item {
  int id;
  char *WEAVEC_OWNED name;
};
struct list {
  struct item *WEAVEC_OWNED WEAVEC_COUNTED_BY(count) items;
  size_t count;
};

static void merge(struct item *into, struct item *from) {
  if (!into->name) {
    into->name = from->name;
    from->name = NULL;
  }
  free(from->name);
  from->name = NULL;
  from->id = 0;
}

static void merge_all(struct list *l) {
  for (size_t i = 0; i < l->count; i++)
    for (size_t j = i + 1; j < l->count; j++)
      if (l->items[i].id != 0 && l->items[i].id == l->items[j].id)
        merge(&l->items[i], &l->items[j]);
}

static struct item *find(struct list *l, int id) {
  for (size_t i = 0; i < l->count; i++)
    if (l->items[i].id == id)
      return &l->items[i];
  return NULL;
}

static void merge_two(struct list *l, int x, int y) {
  struct item *a = find(l, x), *b = find(l, y);
  if (!a || !b || a == b)
    return;
  merge(a, b);
}

static void print(const struct list *l) {
  for (size_t i = 0; i < l->count; i++)
    printf("%d:%s ", l->items[i].id, l->items[i].name ? l->items[i].name : "-");
  printf("\n");
}

int main(void) {
  static const int ids[] = {3, 1, 3, 2, 1, 4};
  struct list l = {0};
  struct item *items = calloc(6, sizeof *items);
  if (!items)
    return 1;
  for (int i = 0; i < 6; i++) {
    char text[8];
    snprintf(text, sizeof text, "n%d", i);
    items[i].id = ids[i];
    if (i != 1)
      items[i].name = strdup(text);
  }
  l.items = items;
  l.count = 6;
  merge_all(&l);
  print(&l); // CHECK: 3:n0 1:n4 0:- 2:n3 0:- 4:n5
  merge_two(&l, 3, 2);
  merge_two(&l, 4, 4);
  print(&l); // CHECK: 3:n0 1:n4 0:- 0:- 0:- 4:n5
  for (size_t i = 0; i < l.count; i++)
    free(l.items[i].name);
  free(l.items);
  return 0;
}
