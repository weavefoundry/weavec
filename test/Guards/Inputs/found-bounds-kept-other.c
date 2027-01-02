#include <stdlib.h>
#include <weavec.h>
#include "found-bounds-kept.h"

static int *WEAVEC_OWNED spare;

void look(const struct buffer *b, int i, int each) {
  if (each == 0 || i % each != 0 || b->count == 0)
    return;
  free(spare);
  spare = malloc(sizeof(int));
}

void change(struct buffer *b, int how) {
  if (how == SHRINK) {
    int *less = realloc(b->items, 6 * sizeof(int));
    if (less != NULL)
      b->items = less;
    return;
  }
  free(b->items);
  b->items = calloc(4, sizeof(int));
}
