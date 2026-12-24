// RFC 0043: a JSON value: a tagged union of strings, arrays and objects, written as a C programmer would,
// with no annotation but the owners and the counts; it runs clean.
// CLEAN
// FLAGS: -O2 -fweavec-safe
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

enum json_type { JSON_NULL, JSON_BOOL, JSON_NUMBER, JSON_STRING, JSON_ARRAY, JSON_OBJECT };
struct json;
struct member;
struct json {
  enum json_type type;
  union {
    bool boolean WEAVEC_WHEN(JSON_BOOL);
    double number WEAVEC_WHEN(JSON_NUMBER);
    char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED_OR_NULL string WEAVEC_WHEN(JSON_STRING);
    struct {
      struct json *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) items;
      size_t len, cap;
    } array WEAVEC_WHEN(JSON_ARRAY);
    struct {
      struct member *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) members;
      size_t len, cap;
    } object WEAVEC_WHEN(JSON_OBJECT);
  } u WEAVEC_TAGGED_BY(type);
};
struct member {
  char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED_OR_NULL key;
  struct json value;
};

void json_clear(struct json *WEAVEC_DROPS v) {
  switch (v->type) {
  case JSON_STRING:
    free(v->u.string);
    break;
  case JSON_ARRAY:
    for (size_t i = 0; i < v->u.array.len; i++)
      json_clear(&v->u.array.items[i]);
    free(v->u.array.items);
    break;
  case JSON_OBJECT:
    for (size_t i = 0; i < v->u.object.len; i++) {
      free(v->u.object.members[i].key);
      v->u.object.members[i].key = NULL;
      json_clear(&v->u.object.members[i].value);
    }
    free(v->u.object.members);
    break;
  default:
    break;
  }
  v->type = JSON_NULL;
}

struct json json_number(double d) {
  return (struct json){.type = JSON_NUMBER, .u.number = d};
}

int json_string(struct json *WEAVEC_DROPS out, const char *WEAVEC_NULL_TERMINATED s) {
  json_clear(out);
  (void)s;
  return 0;
}

bool json_set_string(struct json *v, const char *WEAVEC_NULL_TERMINATED s) {
  char *copy = strdup(s);
  if (!copy)
    return false;
  json_clear(v);
  v->type = JSON_STRING;
  v->u.string = copy;
  return true;
}

bool json_append(struct json *a, struct json item) {
  if (a->type != JSON_ARRAY) {
    json_clear(&item);
    return false;
  }
  if (a->u.array.len == a->u.array.cap) {
    size_t cap = a->u.array.cap ? a->u.array.cap * 2 : 4;
    struct json *items = realloc(a->u.array.items, cap * sizeof *items);
    if (!items) {
      json_clear(&item);
      return false;
    }
    a->u.array.items = items;
    a->u.array.cap = cap;
  }
  a->u.array.items[a->u.array.len++] = item;
  return true;
}

void json_print(const struct json *v) {
  switch (v->type) {
  case JSON_NULL: printf("null"); break;
  case JSON_BOOL: printf(v->u.boolean ? "true" : "false"); break;
  case JSON_NUMBER: printf("%g", v->u.number); break;
  case JSON_STRING: printf("\"%s\"", v->u.string ? v->u.string : ""); break;
  case JSON_ARRAY:
    printf("[");
    for (size_t i = 0; i < v->u.array.len; i++) {
      if (i) printf(",");
      json_print(&v->u.array.items[i]);
    }
    printf("]");
    break;
  case JSON_OBJECT:
    printf("{");
    for (size_t i = 0; i < v->u.object.len; i++) {
      if (i) printf(",");
      printf("\"%s\":", v->u.object.members[i].key ? v->u.object.members[i].key : "");
      json_print(&v->u.object.members[i].value);
    }
    printf("}");
    break;
  }
}

int main(void) {
  struct json a = {.type = JSON_ARRAY};
  for (int i = 0; i < 6; i++)
    json_append(&a, json_number(i));
  struct json s = {0};
  if (json_set_string(&s, "hi"))
    json_append(&a, s);
  json_print(&a);
  puts("");
  json_clear(&a);
  return 0;
}
