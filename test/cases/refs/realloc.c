// RFC 0058 with RFC 0055's typed realloc: a reference into a block that
// realloc moved. The old block, referenced, waits for a sweep: the stale
// reference reads it, its old value or zero, never another object's.
// CLEAN
// FLAGS: -O2 -fweavec-safe
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct cell { long value; long pad; };
struct view { struct cell *first; };

__attribute__((noinline)) long first(const struct view *v) { return v->first->value; }

WEAVEC_GUARDED int main(void) {
  struct view v = {0};
  struct cell *cells = calloc(2, sizeof *cells);
  if (cells == NULL)
    return 1;
  cells[0].value = 7;
  v.first = cells;
  struct cell *grown = realloc(cells, 4096 * sizeof *cells);
  if (grown == NULL)
    return 1;
  struct cell *other = calloc(2, sizeof *other);
  if (other == NULL)
    return 1;
  other[0].value = 1234;
  const long seen = first(&v);
  printf("%ld\n", seen);
  if (seen != 0 && seen != 7)
    abort();
  free(other);
  free(grown);
  return 0;
}
