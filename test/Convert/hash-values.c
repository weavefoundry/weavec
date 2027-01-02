// A hash map of tagged values with tombstones, lists within them, callbacks
// and a report in the order of the keys.
// RUN: %convert %s
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef enum { V_NIL, V_INT, V_STR, V_LIST } VKind;
typedef struct Value Value;
struct Value {
  VKind kind;
  union {
    int64_t num;
    char *str;
    struct {
      Value *items;
      size_t len, cap;
    } list;
  };
};
typedef struct {
  char *key;
  Value value;
  bool dead;
} Entry;
typedef struct {
  Entry *entries;
  size_t cap, live, used;
} Map;
static void *xrealloc(void *p, size_t n) {
  void *q = realloc(p, n);
  if (!q) {
    fputs("no memory\n", stderr);
    exit(2);
  }
  return q;
}
static char *xstrdup(const char *s) {
  size_t n = strlen(s) + 1;
  return memcpy(xrealloc(NULL, n), s, n);
}
static void value_free(Value *v) {
  switch (v->kind) {
  case V_STR:
    free(v->str);
    break;
  case V_LIST:
    for (size_t i = 0; i < v->list.len; i++)
      value_free(&v->list.items[i]);
    free(v->list.items);
    break;
  case V_NIL:
  case V_INT:
    break;
  }
  *v = (Value){V_NIL};
}
static Value v_int(int64_t n) { return (Value){.kind = V_INT, .num = n}; }
static Value v_str(const char *s) {
  return (Value){.kind = V_STR, .str = xstrdup(s)};
}
static Value v_list(void) { return (Value){.kind = V_LIST}; }
static void list_push(Value *list, Value v) {
  if (list->kind != V_LIST) {
    value_free(&v);
    return;
  }
  if (list->list.len == list->list.cap) {
    list->list.cap = list->list.cap ? list->list.cap * 2 : 4;
    list->list.items =
        xrealloc(list->list.items, list->list.cap * sizeof(Value));
  }
  list->list.items[list->list.len++] = v;
}
static Value value_copy(const Value *v) {
  switch (v->kind) {
  case V_INT:
    return v_int(v->num);
  case V_STR:
    return v_str(v->str);
  case V_LIST: {
    Value out = v_list();
    for (size_t i = 0; i < v->list.len; i++)
      list_push(&out, value_copy(&v->list.items[i]));
    return out;
  }
  case V_NIL:
    break;
  }
  return (Value){V_NIL};
}
static uint32_t hash(const char *s) {
  uint32_t h = 2166136261u;
  while (*s)
    h = (h ^ (uint8_t)*s++) * 16777619u;
  return h;
}
static Entry *map_slot(const Map *m, const char *key) {
  Entry *grave = NULL;
  for (size_t i = hash(key) & (m->cap - 1);; i = (i + 1) & (m->cap - 1)) {
    Entry *e = &m->entries[i];
    if (!e->key) {
      if (e->dead) {
        if (!grave)
          grave = e;
      } else
        return grave ? grave : e;
    } else if (strcmp(e->key, key) == 0)
      return e;
  }
}
static void map_grow(Map *m) {
  Map bigger = {.cap = m->cap ? m->cap * 2 : 8};
  bigger.entries = calloc(bigger.cap, sizeof *bigger.entries);
  if (!bigger.entries)
    exit(2);
  for (size_t i = 0; i < m->cap; i++) {
    Entry *e = &m->entries[i];
    if (!e->key)
      continue;
    *map_slot(&bigger, e->key) = *e;
    bigger.live++;
    bigger.used++;
  }
  free(m->entries);
  *m = bigger;
}
static Value *map_put(Map *m, const char *key, Value v) {
  if ((m->used + 1) * 4 > m->cap * 3)
    map_grow(m);
  Entry *e = map_slot(m, key);
  if (e->key)
    value_free(&e->value);
  else {
    e->key = xstrdup(key);
    m->live++;
    if (!e->dead)
      m->used++;
    e->dead = false;
  }
  e->value = v;
  return &e->value;
}
static const Value *map_get(const Map *m, const char *key) {
  if (!m->cap)
    return NULL;
  const Entry *e = map_slot(m, key);
  return e->key ? &e->value : NULL;
}
static bool map_del(Map *m, const char *key) {
  if (!m->cap)
    return false;
  Entry *e = map_slot(m, key);
  if (!e->key)
    return false;
  free(e->key);
  e->key = NULL;
  value_free(&e->value);
  e->dead = true;
  m->live--;
  return true;
}
static bool map_each(const Map *m,
                     bool (*visit)(const char *key, const Value *v, void *ctx),
                     void *ctx) {
  for (size_t i = 0; i < m->cap; i++)
    if (m->entries[i].key &&
        !visit(m->entries[i].key, &m->entries[i].value, ctx))
      return false;
  return true;
}
static void map_free(Map *m) {
  for (size_t i = 0; i < m->cap; i++) {
    free(m->entries[i].key);
    value_free(&m->entries[i].value);
  }
  free(m->entries);
  *m = (Map){0};
}
struct keys {
  const char **at;
  size_t len;
};
static bool collect(const char *key, const Value *v, void *ctx) {
  (void)v;
  struct keys *k = ctx;
  k->at[k->len++] = key;
  return true;
}
static int by_name(const void *a, const void *b) {
  return strcmp(*(const char *const *)a, *(const char *const *)b);
}
static void print_value(const Value *v, int depth) {
  switch (v->kind) {
  case V_NIL:
    printf("null");
    break;
  case V_INT:
    printf("%lld", (long long)v->num);
    break;
  case V_STR:
    putchar('"');
    for (const char *p = v->str; *p; p++) {
      if (*p == '"' || *p == '\\')
        putchar('\\');
      putchar(*p);
    }
    putchar('"');
    break;
  case V_LIST:
    putchar('[');
    for (size_t i = 0; i < v->list.len; i++) {
      if (i)
        printf(", ");
      print_value(&v->list.items[i], depth + 1);
    }
    putchar(']');
    break;
  }
}
static void map_print(const Map *m) {
  struct keys k = {xrealloc(NULL, (m->live + 1) * sizeof(char *)), 0};
  map_each(m, collect, &k);
  qsort(k.at, k.len, sizeof *k.at, by_name);
  printf("{\n");
  for (size_t i = 0; i < k.len; i++) {
    const Value *v = map_get(m, k.at[i]);
    printf("  \"%s\": ", k.at[i]);
    print_value(v, 1);
    printf("%s\n", i + 1 < k.len ? "," : "");
  }
  printf("}\n");
  free(k.at);
}
struct sum {
  int64_t total;
  const char *until;
};
static bool add(const char *key, const Value *v, void *ctx) {
  struct sum *s = ctx;
  if (s->until && strcmp(key, s->until) == 0)
    return false;
  if (v->kind == V_INT)
    s->total += v->num;
  return true;
}
int main(void) {
  Map m = {0};
  char key[16];
  for (int i = 0; i < 40; i++) {
    snprintf(key, sizeof key, "k%d", i);
    map_put(&m, key, i % 3 ? v_int(i) : v_str(key));
  }
  for (int i = 0; i < 40; i++)
    if (i % 7) {
      snprintf(key, sizeof key, "k%d", i);
      if (!map_del(&m, key))
        puts("?");
    }
  Value *l = map_put(&m, "list", v_list());
  list_push(l, v_int(1));
  list_push(l, v_str("a \"b\""));
  Value inner = v_list();
  for (int i = 0; i < 6; i++)
    list_push(&inner, v_int(i * i));
  list_push(l, inner);
  map_put(&m, "copy", value_copy(map_get(&m, "list")));
  map_put(&m, "k7", (Value){V_NIL});
  printf("%d %zu\n", map_del(&m, "none"), m.live);
  map_print(&m);
  struct sum s = {0};
  bool all = map_each(&m, add, &s);
  printf("%lld %d\n", (long long)s.total, all);
  map_free(&m);
  return 0;
}
