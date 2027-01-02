// Property lists: nested arrays and dictionaries that are parsed, copied,
// merged and printed.
// RUN: %convert %s
/* Property lists: parse, edit and print nested dictionaries and arrays. */
#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum kind { P_STRING, P_ARRAY, P_DICT };
struct plist;
struct pair {
  char *key;
  struct plist *value;
  struct pair *next;
};
struct plist {
  enum kind kind;
  char *string;
  struct plist **items;
  size_t count, capacity;
  struct pair *pairs;
};
struct parser {
  const char *at;
  int line;
  char error[64];
};

static struct plist *plist_new(enum kind kind) {
  struct plist *p = calloc(1, sizeof *p);
  if (p)
    p->kind = kind;
  return p;
}
static void plist_free(struct plist *p) {
  if (!p)
    return;
  free(p->string);
  for (size_t i = 0; i < p->count; i++)
    plist_free(p->items[i]);
  free(p->items);
  while (p->pairs) {
    struct pair *pair = p->pairs;
    p->pairs = pair->next;
    free(pair->key);
    plist_free(pair->value);
    free(pair);
  }
  free(p);
}
static bool fail(struct parser *ps, const char *what) {
  if (!ps->error[0])
    snprintf(ps->error, sizeof ps->error, "line %d: %s", ps->line, what);
  return false;
}
static void skip(struct parser *ps) {
  for (;; ps->at++) {
    if (*ps->at == '\n')
      ps->line++;
    if (!isspace((unsigned char)*ps->at))
      return;
  }
}
static bool take(struct parser *ps, char c) {
  skip(ps);
  if (*ps->at != c)
    return false;
  ps->at++;
  return true;
}
static char *word(struct parser *ps) {
  skip(ps);
  bool quoted = *ps->at == '"';
  if (quoted)
    ps->at++;
  const char *start = ps->at;
  while (*ps->at &&
         (quoted ? *ps->at != '"'
                 : isalnum((unsigned char)*ps->at) || *ps->at == '_'))
    ps->at++;
  size_t length = (size_t)(ps->at - start);
  if (quoted) {
    if (*ps->at != '"') {
      fail(ps, "unterminated string");
      return NULL;
    }
    ps->at++;
  } else if (length == 0) {
    fail(ps, "a value expected");
    return NULL;
  }
  char *s = malloc(length + 1);
  if (!s)
    return NULL;
  memcpy(s, start, length);
  s[length] = '\0';
  return s;
}
static bool append(struct plist *array, struct plist *item) {
  if (array->count == array->capacity) {
    size_t capacity = array->capacity ? array->capacity * 2 : 2;
    struct plist **items = realloc(array->items, capacity * sizeof *items);
    if (!items)
      return false;
    array->items = items;
    array->capacity = capacity;
  }
  array->items[array->count++] = item;
  return true;
}
static struct plist *dict_get(const struct plist *dict, const char *key) {
  for (struct pair *p = dict->pairs; p; p = p->next)
    if (strcmp(p->key, key) == 0)
      return p->value;
  return NULL;
}
static bool dict_set(struct plist *dict, char *key, struct plist *value) {
  struct pair **at = &dict->pairs;
  for (; *at; at = &(*at)->next)
    if (strcmp((*at)->key, key) == 0) {
      free(key);
      plist_free((*at)->value);
      (*at)->value = value;
      return true;
    }
  struct pair *p = malloc(sizeof *p);
  if (!p)
    return false;
  p->key = key;
  p->value = value;
  p->next = NULL;
  *at = p;
  return true;
}
static struct plist *parse(struct parser *ps) {
  struct plist *p = NULL;
  if (take(ps, '(')) {
    if (!(p = plist_new(P_ARRAY)))
      return NULL;
    while (!take(ps, ')')) {
      struct plist *item = parse(ps);
      if (!item)
        goto bad;
      if (!append(p, item)) {
        plist_free(item);
        goto bad;
      }
      if (!take(ps, ',')) {
        if (take(ps, ')'))
          break;
        fail(ps, "',' or ')' expected");
        goto bad;
      }
    }
    return p;
  }
  if (take(ps, '{')) {
    if (!(p = plist_new(P_DICT)))
      return NULL;
    while (!take(ps, '}')) {
      char *key = word(ps);
      if (!key)
        goto bad;
      if (!take(ps, '=')) {
        free(key);
        fail(ps, "'=' expected");
        goto bad;
      }
      struct plist *value = parse(ps);
      if (!value) {
        free(key);
        goto bad;
      }
      if (!dict_set(p, key, value)) {
        free(key);
        plist_free(value);
        goto bad;
      }
      if (!take(ps, ';')) {
        fail(ps, "';' expected");
        goto bad;
      }
    }
    return p;
  }
  char *s = word(ps);
  if (!s)
    return NULL;
  if (!(p = plist_new(P_STRING))) {
    free(s);
    return NULL;
  }
  p->string = s;
  return p;
bad:
  plist_free(p);
  return NULL;
}
static void print(const struct plist *p, int depth) {
  switch (p->kind) {
  case P_STRING:
    printf("\"%s\"", p->string);
    break;
  case P_ARRAY:
    printf("(");
    for (size_t i = 0; i < p->count; i++) {
      if (i)
        printf(", ");
      print(p->items[i], depth);
    }
    printf(")");
    break;
  case P_DICT:
    printf("{\n");
    for (const struct pair *e = p->pairs; e; e = e->next) {
      printf("%*s%s = ", 2 * depth + 2, "", e->key);
      print(e->value, depth + 1);
      printf(";\n");
    }
    printf("%*s}", 2 * depth, "");
    break;
  }
}
static struct plist *copy(const struct plist *p) {
  struct plist *c = plist_new(p->kind);
  if (!c)
    return NULL;
  if (p->string && !(c->string = strdup(p->string)))
    goto bad;
  for (size_t i = 0; i < p->count; i++) {
    struct plist *item = copy(p->items[i]);
    if (!item || !append(c, item)) {
      plist_free(item);
      goto bad;
    }
  }
  for (const struct pair *e = p->pairs; e; e = e->next) {
    char *key = strdup(e->key);
    struct plist *value = copy(e->value);
    if (!key || !value || !dict_set(c, key, value)) {
      free(key);
      plist_free(value);
      goto bad;
    }
  }
  return c;
bad:
  plist_free(c);
  return NULL;
}
static bool dict_merge(struct plist *into, const struct plist *from) {
  for (const struct pair *e = from->pairs; e; e = e->next) {
    struct plist *there = dict_get(into, e->key);
    if (there && there->kind == P_DICT && e->value->kind == P_DICT) {
      if (!dict_merge(there, e->value))
        return false;
      continue;
    }
    char *key = strdup(e->key);
    struct plist *value = copy(e->value);
    if (!key || !value || !dict_set(into, key, value)) {
      free(key);
      plist_free(value);
      return false;
    }
  }
  return true;
}
static bool dict_remove(struct plist *dict, const char *key) {
  for (struct pair **at = &dict->pairs; *at; at = &(*at)->next)
    if (strcmp((*at)->key, key) == 0) {
      struct pair *p = *at;
      *at = p->next;
      free(p->key);
      plist_free(p->value);
      free(p);
      return true;
    }
  return false;
}
static struct plist *read(const char *text) {
  struct parser ps = {.at = text, .line = 1};
  struct plist *p = parse(&ps);
  skip(&ps);
  if (p && *ps.at) {
    fail(&ps, "text after the value");
    plist_free(p);
    p = NULL;
  }
  if (!p)
    printf("error: %s\n", ps.error);
  return p;
}
int main(void) {
  struct plist *base = read("{ name = weave; size = { w = 10; h = 20; };\n  "
                            "tags = (a, \"b c\", (d)); }");
  struct plist *over =
      read("{ size = { h = 25; d = 1; }; tags = (); extra = { x = y; }; }");
  if (!base || !over)
    return 1;
  print(base, 0);
  printf("\n");
  if (!dict_merge(base, over))
    return 1;
  plist_free(over);
  bool gone = dict_remove(base, "name"), again = dict_remove(base, "name");
  printf("%d %d\n", gone, again);
  print(base, 0);
  printf("\n");
  plist_free(base);
  plist_free(read("{ a = (1, 2; }"));
  plist_free(read("{ a = \"x; }"));
  plist_free(read("( a )\n\n b"));
  return 0;
}
