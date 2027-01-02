// RFC 0043 amendment 156: parentheses change nothing. A macro writes them
// around each of its arguments, so `(v)->items` and `v->items` are one place.
// RUN: %weavec_cc -std=gnu17 -O1 -fweavec-safe -fsyntax-only -Xclang -verify %s
// expected-no-diagnostics
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct item {
  char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED name;
};
struct list {
  struct item *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) items;
  size_t cap;
  size_t n;
};
#define ITEMS(l) ((l)->items)
#define AT(l, i) (((l)->items)[(i)])

void swap_last(struct list *l) {
  struct item held = (AT(l, 0));
  (AT(l, 0) = (l->items[(l)->n - 1]));
  (l->items[l->n - 1] = held);
}
void drop(struct list *l, size_t at) {
  free(((AT(l, at)).name));
  memmove((&((l->items)[(at)])), (&AT(l, at + 1)),
          ((l->n - at - 1) * sizeof(*(ITEMS(l)))));
  l->n--;
  (l->items[l->n] = (struct item){0});
}
void clear(struct list *l) {
  for (size_t i = 0; (i < (l->n)); (i++))
    (free(((l)->items[i]).name));
  (free(ITEMS(l)));
  (memset((l), 0, sizeof(*(l))));
}

struct bytes {
  char *WEAVEC_OWNED data;
  struct bytes *WEAVEC_OWNED next;
};
void put(struct bytes *b, size_t n) {
  (b)->data = (realloc((b->data), (n)));
  if ((!(b->data)))
    (abort());
}
void rotate(struct bytes *WEAVEC_OWNED *root) {
  struct bytes *y = ((*root)->next);
  if ((y) == (NULL))
    return;
  ((*(root))->next = ((y)->next));
  ((y->next) = (*root));
  ((*root) = (y));
}
