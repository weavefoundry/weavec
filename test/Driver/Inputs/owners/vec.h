#ifndef OWNERS_VEC_H
#define OWNERS_VEC_H
#include <stddef.h>

struct vec {
  char **items;
  size_t count, capacity;
};
struct vec *vec_new(void);
int vec_add(struct vec *v, const char *text);
const char *vec_at(const struct vec *v, size_t i);
void vec_clear(struct vec *v);
void vec_free(struct vec *v);
#endif
