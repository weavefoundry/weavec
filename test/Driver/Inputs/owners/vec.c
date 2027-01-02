#include "vec.h"
#include <stdlib.h>
#include <string.h>

struct vec *vec_new(void) {
  struct vec *v = calloc(1, sizeof *v);
  return v;
}

int vec_add(struct vec *v, const char *text) {
  if (v->count == v->capacity) {
    size_t capacity = v->capacity ? v->capacity * 2 : 8;
    char **items = realloc(v->items, capacity * sizeof *items);
    if (items == NULL)
      return -1;
    v->items = items;
    v->capacity = capacity;
  }
  char *copy = strdup(text);
  if (copy == NULL)
    return -1;
  v->items[v->count++] = copy;
  return 0;
}

const char *vec_at(const struct vec *v, size_t i) {
  return i < v->count ? v->items[i] : NULL;
}

void vec_clear(struct vec *v) {
  for (size_t i = 0; i < v->count; i++)
    free(v->items[i]);
  free(v->items);
  v->items = NULL;
  v->count = v->capacity = 0;
}

void vec_free(struct vec *v) {
  if (v == NULL)
    return;
  vec_clear(v);
  free(v);
}
