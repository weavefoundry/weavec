// A value of one of several types, copied and freed.
// RUN: %convert %s
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum { V_NIL, V_BOOL, V_INT, V_STR, V_LIST } value_type;

typedef struct value value;
struct value {
  value_type type;
  union {
    bool boolean;
    long integer;
    char *string;
    struct {
      value **items;
      size_t count;
    } list;
  } as;
};

static value *value_new(value_type type) {
  value *v = calloc(1, sizeof(value));
  if (v)
    v->type = type;
  return v;
}

value *make_int(long n) {
  value *v = value_new(V_INT);
  if (v)
    v->as.integer = n;
  return v;
}

value *make_string(const char *s) {
  value *v = value_new(V_STR);
  if (!v)
    return NULL;
  v->as.string = strdup(s);
  if (!v->as.string) {
    free(v);
    return NULL;
  }
  return v;
}

void value_free(value *v) {
  if (!v)
    return;
  switch (v->type) {
  case V_STR:
    free(v->as.string);
    break;
  case V_LIST:
    for (size_t i = 0; i < v->as.list.count; i++)
      value_free(v->as.list.items[i]);
    free(v->as.list.items);
    break;
  default:
    break;
  }
  free(v);
}

bool list_append(value *list, value *item) {
  if (!list || list->type != V_LIST || !item) {
    value_free(item);
    return false;
  }
  size_t count = list->as.list.count;
  value **items = realloc(list->as.list.items, (count + 1) * sizeof(value *));
  if (!items) {
    value_free(item);
    return false;
  }
  items[count] = item;
  list->as.list.items = items;
  list->as.list.count = count + 1;
  return true;
}

void value_print(const value *v) {
  switch (v->type) {
  case V_NIL:
    printf("nil");
    break;
  case V_BOOL:
    printf(v->as.boolean ? "true" : "false");
    break;
  case V_INT:
    printf("%ld", v->as.integer);
    break;
  case V_STR:
    printf("\"%s\"", v->as.string);
    break;
  case V_LIST:
    putchar('[');
    for (size_t i = 0; i < v->as.list.count; i++) {
      if (i > 0)
        printf(", ");
      value_print(v->as.list.items[i]);
    }
    putchar(']');
    break;
  }
}

int main(void) {
  value *list = value_new(V_LIST);
  value *inner = value_new(V_LIST);
  if (!list || !inner) {
    value_free(list);
    value_free(inner);
    return 1;
  }
  list_append(inner, make_int(3));
  list_append(inner, value_new(V_NIL));
  list_append(list, make_int(42));
  list_append(list, make_string("hello"));
  list_append(list, inner);
  value *yes = value_new(V_BOOL);
  if (yes)
    yes->as.boolean = true;
  list_append(list, yes);
  value_print(list);
  putchar('\n');
  value_free(list);
  return 0;
}
