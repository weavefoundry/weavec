// Vectors of any type, made by macros.
// RUN: %convert %s
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VEC(T)                                                                 \
  struct {                                                                     \
    T *data;                                                                   \
    size_t len, cap;                                                           \
  }
#define vec_push(v, x)                                                         \
  do {                                                                         \
    if ((v)->len == (v)->cap) {                                                \
      size_t cap_ = (v)->cap ? 2 * (v)->cap : 4;                               \
      void *p_ = realloc((v)->data, cap_ * sizeof *(v)->data);                 \
      if (!p_)                                                                 \
        abort();                                                               \
      (v)->data = p_;                                                          \
      (v)->cap = cap_;                                                         \
    }                                                                          \
    (v)->data[(v)->len++] = (x);                                               \
  } while (0)
#define vec_free(v) (free((v)->data), (v)->data = NULL, (v)->len = (v)->cap = 0)
#define ARRAY_LEN(a) (sizeof(a) / sizeof *(a))

typedef VEC(int) int_vec;
typedef struct item {
  char *name;
  double price;
  int_vec moves;
  VEC(char *) tags;
} item;
typedef VEC(item *) item_vec;
typedef struct entry {
  char *key;
  item *value;
  struct entry *next;
} entry;
typedef struct inventory {
  entry *buckets[8];
  item_vec order;
} inventory;

static char *copy(const char *s) {
  size_t n = strlen(s) + 1;
  char *p = malloc(n);
  if (!p)
    abort();
  return memcpy(p, s, n);
}
static unsigned hash(const char *s) {
  unsigned h = 5381;
  while (*s)
    h = h * 33 + (unsigned char)*s++;
  return h;
}
static item *item_new(const char *name, double price) {
  item *it = calloc(1, sizeof *it);
  if (!it)
    abort();
  it->name = copy(name);
  it->price = price;
  return it;
}
static void item_free(item *it) {
  if (!it)
    return;
  for (size_t i = 0; i < it->tags.len; i++)
    free(it->tags.data[i]);
  vec_free(&it->tags);
  vec_free(&it->moves);
  free(it->name);
  free(it);
}
static item *inventory_get(const inventory *inv, const char *name) {
  for (entry *e = inv->buckets[hash(name) % ARRAY_LEN(inv->buckets)]; e;
       e = e->next)
    if (!strcmp(e->key, name))
      return e->value;
  return NULL;
}
static item *inventory_add(inventory *inv, const char *name, double price) {
  item *it = inventory_get(inv, name);
  if (it) {
    it->price = price;
    return it;
  }
  it = item_new(name, price);
  entry *e = malloc(sizeof *e);
  if (!e)
    abort();
  unsigned h = hash(name) % ARRAY_LEN(inv->buckets);
  *e = (entry){copy(name), it, inv->buckets[h]};
  inv->buckets[h] = e;
  vec_push(&inv->order, it);
  return it;
}
static bool inventory_remove(inventory *inv, const char *name) {
  entry **p = &inv->buckets[hash(name) % ARRAY_LEN(inv->buckets)];
  while (*p && strcmp((*p)->key, name))
    p = &(*p)->next;
  entry *e = *p;
  if (!e)
    return false;
  for (size_t i = 0; i < inv->order.len; i++)
    if (inv->order.data[i] == e->value) {
      memmove(&inv->order.data[i], &inv->order.data[i + 1],
              (inv->order.len - i - 1) * sizeof *inv->order.data);
      inv->order.len--;
      break;
    }
  *p = e->next;
  item_free(e->value);
  free(e->key);
  free(e);
  return true;
}
static void move_stock(item *it, int by) { vec_push(&it->moves, by); }
static void tag(item *it, const char *t) {
  for (size_t i = 0; i < it->tags.len; i++)
    if (!strcmp(it->tags.data[i], t))
      return;
  vec_push(&it->tags, copy(t));
}
static int stock(const item *it) {
  int n = 0;
  for (size_t i = 0; i < it->moves.len; i++)
    n += it->moves.data[i];
  return n;
}
static int by_name(const void *a, const void *b) {
  const item *const *x = a, *const *y = b;
  return strcmp((*x)->name, (*y)->name);
}
static void report(const inventory *inv) {
  item_vec sorted = {0};
  double total = 0;
  for (size_t i = 0; i < inv->order.len; i++)
    vec_push(&sorted, inv->order.data[i]);
  if (sorted.len)
    qsort(sorted.data, sorted.len, sizeof *sorted.data, by_name);
  for (size_t i = 0; i < sorted.len; i++) {
    const item *it = sorted.data[i];
    printf("%-8s %3d x %.2f", it->name, stock(it), it->price);
    for (size_t k = 0; k < it->tags.len; k++)
      printf(" #%s", it->tags.data[k]);
    putchar('\n');
    total += stock(it) * it->price;
  }
  printf("total %.2f\n", total);
  vec_free(&sorted);
}
static void inventory_free(inventory *inv) {
  for (size_t i = 0; i < ARRAY_LEN(inv->buckets); i++) {
    entry *e = inv->buckets[i];
    while (e) {
      entry *next = e->next;
      item_free(e->value);
      free(e->key);
      free(e);
      e = next;
    }
    inv->buckets[i] = NULL;
  }
  vec_free(&inv->order);
}

int main(void) {
  inventory inv = {0};
  static const char *const names[] = {"screw",  "bolt", "nut",  "washer",
                                      "anchor", "hook", "nail", "bolt"};
  for (size_t i = 0; i < ARRAY_LEN(names); i++) {
    item *it = inventory_add(&inv, names[i], 0.1 * (double)(i + 1));
    for (int k = 0; k <= (int)i; k++)
      move_stock(it, 10 * k - 3);
    tag(it, i % 2 ? "steel" : "brass");
    tag(it, "small");
  }
  report(&inv);
  printf("%d\n", inventory_remove(&inv, "nut"));
  printf("%d\n", inventory_remove(&inv, "nut"));
  item *hook = inventory_get(&inv, "hook");
  if (hook)
    tag(hook, "big");
  report(&inv);
  inventory_free(&inv);
  return 0;
}
