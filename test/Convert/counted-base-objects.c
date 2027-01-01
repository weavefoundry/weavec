// RFC 0064 amendment 15: objects that begin with a counted one, and macros
// that are given its address, as an interpreter's are.
// RUN: %convert %s
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef struct Object {
  int rc;
  int type;
} Object;
typedef struct String {
  Object obj;
  size_t len;
  char text[32];
} String;
typedef struct List {
  Object obj;
  size_t len, cap;
  Object **items;
} List;
#define INCREF(o) ((o)->rc++)
static void dealloc(Object *o);
#define DECREF(o)                                                              \
  do {                                                                         \
    if (--(o)->rc == 0)                                                        \
      dealloc(o);                                                              \
  } while (0)
static Object *string_new(const char *s) {
  String *o = malloc(sizeof *o);
  if (!o)
    abort();
  o->obj.rc = 1;
  o->obj.type = 1;
  o->len = strlen(s) < 31 ? strlen(s) : 31;
  memcpy(o->text, s, o->len);
  o->text[o->len] = 0;
  return &o->obj;
}
static List *list_new(void) {
  List *l = calloc(1, sizeof *l);
  if (!l)
    abort();
  l->obj.rc = 1;
  l->obj.type = 2;
  return l;
}
static void list_push(List *l, Object *o) {
  if (l->len == l->cap) {
    size_t cap = l->cap ? l->cap * 2 : 4;
    Object **items = realloc(l->items, cap * sizeof *items);
    if (!items)
      abort();
    l->items = items;
    l->cap = cap;
  }
  INCREF(o);
  l->items[l->len++] = o;
}
static void dealloc(Object *o) {
  if (o->type == 2) {
    List *l = (List *)o;
    for (size_t i = 0; i < l->len; i++)
      DECREF(l->items[i]);
    free(l->items);
  }
  free(o);
}
int main(void) {
  List *l = list_new();
  Object *s = string_new("hello");
  list_push(l, s);
  list_push(l, s);
  DECREF(s);
  printf("%zu %s\n", l->len, ((String *)l->items[1])->text);
  DECREF(&l->obj);
  return 0;
}
