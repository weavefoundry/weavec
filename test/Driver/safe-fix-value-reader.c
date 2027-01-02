// Counted values that are read from a text, copied and shared, in several
// files (RFC 0063, amendment 12; RFC 0064, amendment 16).
// RUN: rm -rf %t && split-file %s %t
// RUN: %weavec_cc -O1 %t/arena_str.c %t/main.c %t/reader.c %t/value.c -o %t/before && %t/before | FileCheck %s --check-prefix=OUT
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix . | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --input-file=%t/reader.h --check-prefix=READER_H
// RUN: %weavec_cc -O1 -fno-weavec %t/arena_str.c %t/main.c %t/reader.c %t/value.c -o %t/plain && %t/plain | FileCheck %s --check-prefix=OUT
// RUN: %weavec_cc -O1 -fweavec-safe %t/arena_str.c %t/main.c %t/reader.c %t/value.c -o %t/after && %t/after | FileCheck %s --check-prefix=OUT
// FIX: errors before, 0 after
// OUT: {{^}}read {inner: {a: 2}, size: [1, 2.5, -3], name: "box"}{{$}}
// OUT-NEXT: {{^}}copy {again: [1, 2.5, -3], name: "box", size: 7, inner: {a: 2}}{{$}}
// OUT-NEXT: {{^}}read [1, [2, [3]], "x"]{{$}}
// OUT-NEXT: {{^}}error at 11: a key before '2}]}'{{$}}
// OUT-NEXT: {{^}}error at 4: what is '?}'{{$}}
// OUT-NEXT: {{^}}all [{inner: {a: 2}, size: [1, 2.5, -3], name: "box"}, [1, [2, [3]], "x"]]{{$}}
// READER_H: int read_value(const char **at, value *WEAVEC_OWNED_IF(return >= 0) *out, char *why, size_t size);
//--- arena_str.h
#ifndef ARENA_STR_H
#define ARENA_STR_H
#include <stddef.h>
typedef struct str {
  char *at;
  size_t len, cap;
} str;
int str_add(str *s, const char *text, size_t n);
int str_addf(str *s, const char *fmt, ...);
char *str_take(str *s);
void str_free(str *s);
#endif
//--- reader.h
#ifndef READER_H
#define READER_H
#include "value.h"
int read_value(const char **at, value **out, char *why, size_t size);
#endif
//--- value.h
#ifndef VALUE_H
#define VALUE_H
#include "arena_str.h"
#include <stdbool.h>
typedef enum { V_NIL, V_NUM, V_STR, V_LIST, V_MAP } vkind;
typedef struct value value;
typedef struct pair {
  char *key;
  value *val;
  struct pair *next;
} pair;
struct value {
  vkind kind;
  int refs;
  union {
    double num;
    char *str;
    struct {
      value **items;
      size_t n, cap;
    } list;
    pair *map;
  } as;
};
value *value_num(double d);
value *value_str(const char *s);
value *value_list(void);
value *value_map(void);
value *value_ref(value *v);
void value_drop(value *v);
bool value_push(value *list, value *item);
bool value_put(value *map, const char *key, value *val);
value *value_get(const value *map, const char *key);
int value_print(const value *v, str *out);
value *value_copy(const value *v);
#endif
//--- arena_str.c
#include "arena_str.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int reserve(str *s, size_t more) {
  if (s->len + more + 1 <= s->cap)
    return 0;
  size_t cap = s->cap ? s->cap : 16;
  while (cap < s->len + more + 1)
    cap *= 2;
  char *at = realloc(s->at, cap);
  if (!at)
    return -1;
  s->at = at;
  s->cap = cap;
  return 0;
}
int str_add(str *s, const char *text, size_t n) {
  if (reserve(s, n) < 0)
    return -1;
  memcpy(s->at + s->len, text, n);
  s->len += n;
  s->at[s->len] = 0;
  return 0;
}
int str_addf(str *s, const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  int n = vsnprintf(NULL, 0, fmt, ap);
  va_end(ap);
  if (n < 0 || reserve(s, (size_t)n) < 0)
    return -1;
  va_start(ap, fmt);
  vsnprintf(s->at + s->len, s->cap - s->len, fmt, ap);
  va_end(ap);
  s->len += (size_t)n;
  return 0;
}
char *str_take(str *s) {
  char *at = s->at;
  s->at = NULL;
  s->len = s->cap = 0;
  return at;
}
void str_free(str *s) { free(str_take(s)); }
//--- main.c
#include "reader.h"
#include <stdio.h>
#include <stdlib.h>
static void show(const char *what, const value *v) {
  str s = {0};
  value_print(v, &s);
  printf("%s %s\n", what, s.at ? s.at : "?");
  str_free(&s);
}
int main(void) {
  const char *const texts[] = {
      "{name: box, size: [1, 2.5, -3], inner: {a: 1, a: 2}}", "[1 [2 [3]] x]",
      "{a: [1, {b 2}]}", "{x: ?}"};
  value *all = value_list();
  for (size_t i = 0; i < sizeof texts / sizeof texts[0]; i++) {
    const char *at = texts[i];
    char why[40] = "no memory";
    value *v;
    if (read_value(&at, &v, why, sizeof why) < 0) {
      printf("error at %d: %s\n", (int)(at - texts[i]), why);
      continue;
    }
    show("read", v);
    value *copy = value_copy(v);
    if (copy && copy->kind == V_MAP) {
      value *size = value_get(copy, "size");
      value_put(copy, "again", value_ref(size));
      value_put(copy, "size", value_num(7));
      show("copy", copy);
    }
    value_drop(copy);
    if (all)
      value_push(all, v);
    else
      value_drop(v);
  }
  show("all", all);
  value_drop(all);
  return 0;
}
//--- reader.c
#include "reader.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static void skip(const char **at) {
  while (isspace((unsigned char)**at) || **at == ',')
    ++*at;
}
static int word(const char **at, str *into) {
  const char *from = *at;
  while (isalnum((unsigned char)**at) || **at == '_')
    ++*at;
  return *at == from ? -1 : str_add(into, from, (size_t)(*at - from));
}
int read_value(const char **at, value **out, char *why, size_t size) {
  *out = NULL;
  skip(at);
  if (**at == '[') {
    ++*at;
    value *list = value_list();
    for (skip(at); list && **at != ']'; skip(at)) {
      value *item;
      if (read_value(at, &item, why, size) < 0) {
        value_drop(list);
        return -1;
      }
      value_push(list, item);
    }
    if (!list)
      return -1;
    ++*at;
    *out = list;
    return 0;
  }
  if (**at == '{') {
    ++*at;
    value *map = value_map();
    for (skip(at); map && **at != '}'; skip(at)) {
      str key = {0};
      value *val = NULL;
      if (word(at, &key) < 0 || *(*at)++ != ':') {
        snprintf(why, size, "a key before '%.8s'", *at);
        goto failed;
      }
      if (read_value(at, &val, why, size) < 0)
        goto failed;
      value_put(map, key.at, val);
      str_free(&key);
      continue;
    failed:
      str_free(&key);
      value_drop(map);
      return -1;
    }
    if (!map)
      return -1;
    ++*at;
    *out = map;
    return 0;
  }
  if (**at == '-' || isdigit((unsigned char)**at)) {
    char *end;
    *out = value_num(strtod(*at, &end));
    *at = end;
    return *out ? 0 : -1;
  }
  str text = {0};
  if (word(at, &text) < 0) {
    snprintf(why, size, "what is '%.8s'", *at);
    return -1;
  }
  *out = value_str(text.at);
  str_free(&text);
  return *out ? 0 : -1;
}
//--- value.c
#include "value.h"
#include <stdlib.h>
#include <string.h>
static value *make(vkind kind) {
  value *v = calloc(1, sizeof *v);
  if (v) {
    v->kind = kind;
    v->refs = 1;
  }
  return v;
}
value *value_num(double d) {
  value *v = make(V_NUM);
  if (v)
    v->as.num = d;
  return v;
}
value *value_str(const char *s) {
  value *v = make(V_STR);
  if (v && !(v->as.str = strdup(s))) {
    free(v);
    return NULL;
  }
  return v;
}
value *value_list(void) { return make(V_LIST); }
value *value_map(void) { return make(V_MAP); }
value *value_ref(value *v) {
  if (v)
    v->refs++;
  return v;
}
void value_drop(value *v) {
  if (!v || --v->refs > 0)
    return;
  switch (v->kind) {
  case V_STR:
    free(v->as.str);
    break;
  case V_LIST:
    for (size_t i = 0; i < v->as.list.n; i++)
      value_drop(v->as.list.items[i]);
    free(v->as.list.items);
    break;
  case V_MAP:
    while (v->as.map) {
      pair *p = v->as.map;
      v->as.map = p->next;
      free(p->key);
      value_drop(p->val);
      free(p);
    }
    break;
  default:
    break;
  }
  free(v);
}
/* Takes `item`, also when it fails. */
bool value_push(value *list, value *item) {
  if (!item || list->kind != V_LIST) {
    value_drop(item);
    return false;
  }
  if (list->as.list.n == list->as.list.cap) {
    size_t cap = list->as.list.cap ? list->as.list.cap * 2 : 4;
    value **items = realloc(list->as.list.items, cap * sizeof *items);
    if (!items) {
      value_drop(item);
      return false;
    }
    list->as.list.items = items;
    list->as.list.cap = cap;
  }
  list->as.list.items[list->as.list.n++] = item;
  return true;
}
bool value_put(value *map, const char *key, value *val) {
  if (!val || map->kind != V_MAP) {
    value_drop(val);
    return false;
  }
  for (pair *p = map->as.map; p; p = p->next)
    if (strcmp(p->key, key) == 0) {
      value_drop(p->val);
      p->val = val;
      return true;
    }
  pair *p = malloc(sizeof *p);
  if (!p) {
    value_drop(val);
    return false;
  }
  p->key = strdup(key);
  p->val = val;
  p->next = map->as.map;
  map->as.map = p;
  return true;
}
value *value_get(const value *map, const char *key) {
  if (map->kind != V_MAP)
    return NULL;
  for (const pair *p = map->as.map; p; p = p->next)
    if (strcmp(p->key, key) == 0)
      return p->val;
  return NULL;
}
int value_print(const value *v, str *out) {
  if (!v)
    return str_add(out, "null", 4);
  switch (v->kind) {
  case V_NIL:
    return str_add(out, "nil", 3);
  case V_NUM:
    return str_addf(out, "%g", v->as.num);
  case V_STR:
    return str_addf(out, "\"%s\"", v->as.str);
  case V_LIST:
    str_add(out, "[", 1);
    for (size_t i = 0; i < v->as.list.n; i++) {
      if (i)
        str_add(out, ", ", 2);
      if (value_print(v->as.list.items[i], out) < 0)
        return -1;
    }
    return str_add(out, "]", 1);
  case V_MAP:
    str_add(out, "{", 1);
    for (const pair *p = v->as.map; p; p = p->next) {
      str_addf(out, "%s: ", p->key);
      if (value_print(p->val, out) < 0)
        return -1;
      if (p->next)
        str_add(out, ", ", 2);
    }
    return str_add(out, "}", 1);
  }
  return -1;
}
value *value_copy(const value *v) {
  value *c = NULL;
  switch (v->kind) {
  case V_NIL:
    return make(V_NIL);
  case V_NUM:
    return value_num(v->as.num);
  case V_STR:
    return value_str(v->as.str);
  case V_LIST:
    c = value_list();
    for (size_t i = 0; c && i < v->as.list.n; i++)
      if (!value_push(c, value_copy(v->as.list.items[i]))) {
        value_drop(c);
        return NULL;
      }
    return c;
  case V_MAP:
    c = value_map();
    for (const pair *p = v->as.map; c && p; p = p->next)
      if (!value_put(c, p->key, value_copy(p->val))) {
        value_drop(c);
        return NULL;
      }
    return c;
  }
  return c;
}
