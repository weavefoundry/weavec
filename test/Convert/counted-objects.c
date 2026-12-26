// A small object system: a count and a type in each object, INCREF and DECREF
// as macros (RFC 0064).
// RUN: %convert %s
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef struct object object;
typedef struct type {
  const char *name;
  void (*print)(const object *);
} type;
struct object {
  int refs;
  const type *type;
  long value;
  char *text;
  object *next;
};
#define INCREF(o) ((o)->refs++)
#define DECREF(o)                                                              \
  do {                                                                         \
    if (--(o)->refs == 0)                                                      \
      object_free(o);                                                          \
  } while (0)
static void object_free(object *o);
static void print_int(const object *o) {
  printf("%ld", o->value);
}
static void print_str(const object *o) {
  printf("\"%s\"", o->text);
}
static const type int_type = {"int", print_int}, str_type = {"str", print_str};
static object *object_new(const type *t) {
  object *o = calloc(1, sizeof(object));
  if (!o) {
    fprintf(stderr, "out of memory\n");
    exit(1);
  }
  o->refs = 1;
  o->type = t;
  return o;
}
static object *new_int(long v) {
  object *o = object_new(&int_type);
  o->value = v;
  return o;
}
static object *new_str(const char *s) {
  object *o = object_new(&str_type);
  o->text = strdup(s);
  if (!o->text)
    exit(1);
  return o;
}
static void object_free(object *o) {
  if (o->next)
    DECREF(o->next);
  free(o->text);
  free(o);
}
struct list {
  object *items[16];
  int count;
};
static void list_push(struct list *l, object *o) {
  if (l->count == 16)
    return;
  INCREF(o);
  l->items[l->count++] = o;
}
static object *list_get(struct list *l, int i) {
  if (i < 0 || i >= l->count)
    return NULL;
  object *o = l->items[i];
  INCREF(o);
  return o;
}
static void list_clear(struct list *l) {
  for (int i = 0; i < l->count; i++)
    DECREF(l->items[i]);
  l->count = 0;
}
int main(void) {
  struct list l = {0};
  object *one = new_int(1), *hi = new_str("hi");
  list_push(&l, one);
  list_push(&l, hi);
  list_push(&l, one);
  INCREF(hi);
  one->next = hi;
  DECREF(one);
  DECREF(hi);
  object *got = list_get(&l, 0);
  if (got) {
    got->type->print(got);
    printf(" %s %d\n", got->type->name, got->refs);
    DECREF(got);
  }
  for (int i = 0; i < l.count; i++) {
    l.items[i]->type->print(l.items[i]);
    printf(" refs %d\n", l.items[i]->refs);
  }
  list_clear(&l);
  return 0;
}
