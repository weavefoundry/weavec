// A dynamic language's values, passed by value: strings and lists in a tagged
// union are counted (RFC 0064).
// RUN: %convert %s
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* A small dynamic language's values: strings, lists and maps are counted. */
typedef enum { V_NIL, V_INT, V_STR, V_LIST } vtype;
struct list;
typedef struct {
  int refs;
  size_t len;
  char *bytes;
} str;
typedef struct value {
  vtype type;
  union {
    long i;
    str *s;
    struct list *l;
  } u;
} value;
typedef struct list {
  int refs;
  value *items;
  size_t n, cap;
} list;

static str *str_new(const char *text) {
  str *s = malloc(sizeof *s);
  if (!s)
    abort();
  s->refs = 1;
  s->len = strlen(text);
  s->bytes = malloc(s->len + 1);
  if (!s->bytes)
    abort();
  memcpy(s->bytes, text, s->len + 1);
  return s;
}

value v_int(long i) {
  value v;
  v.type = V_INT;
  v.u.i = i;
  return v;
}
value v_str(const char *text) {
  value v;
  v.type = V_STR;
  v.u.s = str_new(text);
  return v;
}
value v_list(void) {
  value v;
  v.type = V_LIST;
  v.u.l = calloc(1, sizeof *v.u.l);
  if (!v.u.l)
    abort();
  v.u.l->refs = 1;
  return v;
}

value v_ref(value v) {
  switch (v.type) {
  case V_STR:
    v.u.s->refs++;
    break;
  case V_LIST:
    v.u.l->refs++;
    break;
  default:
    break;
  }
  return v;
}

void v_unref(value v) {
  switch (v.type) {
  case V_NIL:
  case V_INT:
    break;
  case V_STR:
    if (--v.u.s->refs == 0) {
      free(v.u.s->bytes);
      free(v.u.s);
    }
    break;
  case V_LIST:
    if (--v.u.l->refs == 0) {
      for (size_t i = 0; i < v.u.l->n; i++)
        v_unref(v.u.l->items[i]);
      free(v.u.l->items);
      free(v.u.l);
    }
    break;
  }
}

/* Takes over `item`. */
void v_push(value to, value item) {
  if (to.type != V_LIST) {
    v_unref(item);
    return;
  }
  list *l = to.u.l;
  if (l->n == l->cap) {
    size_t cap = l->cap ? l->cap * 2 : 4;
    value *items = realloc(l->items, cap * sizeof *items);
    if (!items)
      abort();
    l->items = items;
    l->cap = cap;
  }
  l->items[l->n++] = item;
}

value v_get(value from, size_t i) {
  if (from.type != V_LIST || i >= from.u.l->n) {
    value nil;
    nil.type = V_NIL;
    return nil;
  }
  return v_ref(from.u.l->items[i]);
}

void v_print(value v) {
  switch (v.type) {
  case V_NIL:
    printf("nil");
    break;
  case V_INT:
    printf("%ld", v.u.i);
    break;
  case V_STR:
    printf("\"%s\"", v.u.s->bytes);
    break;
  case V_LIST:
    printf("[");
    for (size_t i = 0; i < v.u.l->n; i++) {
      if (i)
        printf(", ");
      v_print(v.u.l->items[i]);
    }
    printf("]");
    break;
  }
}

int main(void) {
  value all = v_list();
  value name = v_str("name");
  v_push(all, v_ref(name));
  v_push(all, v_int(42));
  value inner = v_list();
  v_push(inner, name);
  v_push(inner, v_int(7));
  v_push(all, inner);
  v_push(all, v_get(all, 0));
  v_print(all);
  putchar('\n');
  value first = v_get(all, 2);
  v_unref(all);
  v_print(first);
  putchar('\n');
  v_unref(first);
  return 0;
}
