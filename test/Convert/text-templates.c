// Text templates with sections, over a tree of values.
// RUN: %convert %s
// Templates: {{name}}, {{#list}}...{{/list}}, {{^empty}}...{{/empty}}, over a
// tree of values.
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum { T_STRING, T_LIST, T_MAP } type_t;
typedef struct value value;
typedef struct {
  char *key;
  value *item;
} entry;
struct value {
  type_t type;
  union {
    char *string;
    struct {
      value **items;
      size_t count, capacity;
    } list;
    struct {
      entry *entries;
      size_t count, capacity;
    } map;
  } u;
};
typedef struct {
  char *data;
  size_t length, capacity;
} text;

static void *check(void *p) {
  if (!p) {
    fputs("no memory\n", stderr);
    exit(1);
  }
  return p;
}
static void text_add(text *t, const char *s, size_t n) {
  if (t->length + n + 1 > t->capacity) {
    size_t capacity = t->capacity ? t->capacity : 32;
    while (capacity < t->length + n + 1)
      capacity *= 2;
    t->data = check(realloc(t->data, capacity));
    t->capacity = capacity;
  }
  memcpy(t->data + t->length, s, n);
  t->length += n;
  t->data[t->length] = '\0';
}
static value *value_string(const char *s) {
  value *v = check(calloc(1, sizeof *v));
  v->type = T_STRING;
  v->u.string = check(strdup(s));
  return v;
}
static value *value_list(void) {
  value *v = check(calloc(1, sizeof *v));
  v->type = T_LIST;
  return v;
}
static value *value_map(void) {
  value *v = check(calloc(1, sizeof *v));
  v->type = T_MAP;
  return v;
}
static void value_free(value *v) {
  if (!v)
    return;
  switch (v->type) {
  case T_STRING:
    free(v->u.string);
    break;
  case T_LIST:
    for (size_t i = 0; i < v->u.list.count; i++)
      value_free(v->u.list.items[i]);
    free(v->u.list.items);
    break;
  case T_MAP:
    for (size_t i = 0; i < v->u.map.count; i++) {
      free(v->u.map.entries[i].key);
      value_free(v->u.map.entries[i].item);
    }
    free(v->u.map.entries);
    break;
  }
  free(v);
}
static value *list_add(value *list, value *item) {
  if (list->type != T_LIST)
    abort();
  if (list->u.list.count == list->u.list.capacity) {
    size_t capacity = list->u.list.capacity ? list->u.list.capacity * 2 : 4;
    list->u.list.items = check(
        realloc(list->u.list.items, capacity * sizeof *list->u.list.items));
    list->u.list.capacity = capacity;
  }
  list->u.list.items[list->u.list.count++] = item;
  return item;
}
static void map_set(value *map, const char *key, value *item) {
  if (map->type != T_MAP)
    abort();
  for (size_t i = 0; i < map->u.map.count; i++)
    if (strcmp(map->u.map.entries[i].key, key) == 0) {
      value_free(map->u.map.entries[i].item);
      map->u.map.entries[i].item = item;
      return;
    }
  if (map->u.map.count == map->u.map.capacity) {
    size_t capacity = map->u.map.capacity ? map->u.map.capacity * 2 : 4;
    map->u.map.entries = check(
        realloc(map->u.map.entries, capacity * sizeof *map->u.map.entries));
    map->u.map.capacity = capacity;
  }
  map->u.map.entries[map->u.map.count++] = (entry){check(strdup(key)), item};
}
static const value *map_get(const value *map, const char *key, size_t n) {
  if (map->type != T_MAP)
    return NULL;
  for (size_t i = 0; i < map->u.map.count; i++)
    if (strlen(map->u.map.entries[i].key) == n &&
        memcmp(map->u.map.entries[i].key, key, n) == 0)
      return map->u.map.entries[i].item;
  return NULL;
}
typedef struct scope {
  const value *value;
  const struct scope *up;
} scope;
static const value *look(const scope *s, const char *key, size_t n) {
  if (n == 1 && key[0] == '.')
    return s->value;
  for (; s; s = s->up) {
    const value *v = map_get(s->value, key, n);
    if (v)
      return v;
  }
  return NULL;
}
static bool truthy(const value *v) {
  if (!v)
    return false;
  if (v->type == T_LIST)
    return v->u.list.count > 0;
  if (v->type == T_STRING)
    return v->u.string[0] != '\0';
  return true;
}
static const char *find_close(const char *at, const char *name, size_t n) {
  int depth = 0;
  while ((at = strstr(at, "{{"))) {
    const char *tag = at + 2;
    if ((tag[0] == '#' || tag[0] == '^') && strncmp(tag + 1, name, n) == 0 &&
        strncmp(tag + 1 + n, "}}", 2) == 0)
      depth++;
    if (tag[0] == '/' && strncmp(tag + 1, name, n) == 0 &&
        strncmp(tag + 1 + n, "}}", 2) == 0 && depth-- == 0)
      return at;
    at = tag;
  }
  return NULL;
}
static bool render(text *out, const char *at, const char *end, const scope *s) {
  while (at < end) {
    const char *open = strstr(at, "{{");
    if (!open || open >= end) {
      text_add(out, at, (size_t)(end - at));
      return true;
    }
    text_add(out, at, (size_t)(open - at));
    const char *tag = open + 2;
    const char *close = strstr(tag, "}}");
    if (!close)
      return false;
    if (*tag == '#' || *tag == '^') {
      const char *name = tag + 1;
      const size_t n = (size_t)(close - name);
      const char *body = close + 2;
      const char *stop = find_close(body, name, n);
      if (!stop)
        return false;
      const value *v = look(s, name, n);
      if (*tag == '^') {
        if (!truthy(v) && !render(out, body, stop, s))
          return false;
      } else if (v && v->type == T_LIST) {
        for (size_t i = 0; i < v->u.list.count; i++) {
          scope inner = {v->u.list.items[i], s};
          if (!render(out, body, stop, &inner))
            return false;
        }
      } else if (truthy(v)) {
        scope inner = {v, s};
        if (!render(out, body, stop, &inner))
          return false;
      }
      at = stop + n + 5;
    } else {
      const value *v = look(s, tag, (size_t)(close - tag));
      if (v && v->type == T_STRING)
        text_add(out, v->u.string, strlen(v->u.string));
      at = close + 2;
    }
  }
  return true;
}

int main(void) {
  value *root = value_map();
  map_set(root, "title", value_string("Fruit"));
  value *items = value_list();
  const char *names[] = {"apple", "pear", "fig"};
  for (int i = 0; i < 3; i++) {
    value *item = list_add(items, value_map());
    map_set(item, "name", value_string(names[i]));
    value *tags = value_list();
    for (int k = 0; k < i; k++)
      list_add(tags, value_string(k ? "sweet" : "green"));
    map_set(item, "tags", tags);
  }
  map_set(root, "items", items);
  map_set(root, "title", value_string("All fruit"));
  const char *template = "== {{title}} ==\n{{#items}}* {{name}} "
                         "({{title}}):{{#tags}} {{.}}{{/tags}}{{^tags}} "
                         "none{{/tags}}\n{{/items}}{{^more}}no more\n{{/more}}";
  text out = {0};
  scope top = {root, NULL};
  printf("%s", render(&out, template, template + strlen(template), &top)
                   ? out.data
                   : "bad\n");
  out.length = 0;
  const char *bad = "{{#items}}";
  printf("%d\n", render(&out, bad, bad + strlen(bad), &top));
  free(out.data);
  value_free(root);
}
