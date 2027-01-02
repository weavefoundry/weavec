// RFC 0043 amendment 145: a local table of owners is passed to a function that
// only reads it (`T *WEAVEC_OWNED const *`), which says nothing of what the
// caller may do with it.
// RUN: %weavec_cc -fweavec-safe -fsyntax-only -Xclang -verify %s
// expected-no-diagnostics
#include <stdlib.h>
#include <weavec.h>

struct site {
  size_t key;
};
struct sites {
  struct site * WEAVEC_OWNED * WEAVEC_OWNED WEAVEC_COUNTED_BY(room) table;
  size_t room;
};
static size_t find(struct site *WEAVEC_OWNED const *WEAVEC_COUNTED_BY(room)
                       table,
                   size_t room, size_t key) {
  size_t i = key & (room - 1);
  while (table[i] != NULL && table[i]->key != key)
    i = (i + 1) & (room - 1);
  return i;
}
void grow(struct sites *s, size_t room) {
  struct site **more = calloc(room, sizeof *more);
  if (!more)
    abort();
  for (size_t i = 0; i < s->room; i++)
    if (s->table[i]) {
      const size_t to = find(more, room, s->table[i]->key);
      more[to] = s->table[i];
      s->table[i] = NULL;
    }
  free(s->table);
  s->table = more;
  s->room = room;
}
