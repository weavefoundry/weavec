// Values that hold lists of values: functions work on the list in the union
// (RFC 0054 amendment 35).
// RUN: %convert %s
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum kind { NIL, NUMBER, TEXT, LIST };

struct value;
struct list {
  struct value *items;
  size_t count, capacity;
};
struct value {
  enum kind kind;
  union {
    double number;
    char *text;
    struct list list;
  } as;
};

static void value_free(struct value *v);

static void list_free(struct list *l) {
  for (size_t i = 0; i < l->count; i++)
    value_free(&l->items[i]);
  free(l->items);
  l->items = NULL;
  l->count = l->capacity = 0;
}

static void value_free(struct value *v) {
  switch (v->kind) {
  case TEXT:
    free(v->as.text);
    break;
  case LIST:
    list_free(&v->as.list);
    break;
  default:
    break;
  }
  v->kind = NIL;
}

static struct value *list_add(struct list *l) {
  if (l->count == l->capacity) {
    size_t capacity = l->capacity ? l->capacity * 2 : 4;
    struct value *items = realloc(l->items, capacity * sizeof *items);
    if (!items)
      return NULL;
    memset(items + l->capacity, 0, (capacity - l->capacity) * sizeof *items);
    l->items = items;
    l->capacity = capacity;
  }
  return &l->items[l->count++];
}

static int add_text(struct list *l, const char *text) {
  char *copy = strdup(text);
  if (!copy)
    return -1;
  struct value *v = list_add(l);
  if (!v) {
    free(copy);
    return -1;
  }
  v->kind = TEXT;
  v->as.text = copy;
  return 0;
}

static void value_print(const struct value *v);

static void list_print(const struct list *l) {
  printf("(");
  for (size_t i = 0; i < l->count; i++) {
    if (i)
      printf(" ");
    value_print(&l->items[i]);
  }
  printf(")");
}

static void value_print(const struct value *v) {
  switch (v->kind) {
  case NUMBER:
    printf("%g", v->as.number);
    break;
  case TEXT:
    printf("%s", v->as.text);
    break;
  case LIST:
    list_print(&v->as.list);
    break;
  default:
    printf("nil");
  }
}

int main(void) {
  struct value root = {0};
  root.kind = LIST;
  if (add_text(&root.as.list, "define") != 0 ||
      add_text(&root.as.list, "x") != 0) {
    value_free(&root);
    return 1;
  }
  struct value *n = list_add(&root.as.list);
  if (n) {
    n->kind = NUMBER;
    n->as.number = 42;
  }
  struct value *inner = list_add(&root.as.list);
  if (inner) {
    inner->kind = LIST;
    add_text(&inner->as.list, "nested");
  }
  value_print(&root);
  printf("\n");
  value_free(&root);
  return 0;
}
