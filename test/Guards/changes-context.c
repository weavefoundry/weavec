// RFC 0062, amendments 3 and 4: a context that is converted back to its struct
// is an object of that struct, and a string that a function may keep is no way
// to change what the string is a part of. Neither makes a call hold types that
// it cannot release. What could be released is held.
// RUN: %weavec_cc -std=gnu17 -O1 -fweavec-safe -mllvm -weavec-print-held -c %s -o %t.o 2>&1 | FileCheck %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct item {
  struct item *WEAVEC_OWNED next;
  char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED name;
};

struct view {
  const char *WEAVEC_NULL_TERMINATED text;
  int *WEAVEC_OWNED scratch;
};

struct store {
  struct item *WEAVEC_OWNED first;
  struct store *other;
  struct view *view;
  int seen;
};

__attribute__((noinline)) static void clear(struct view *v) {
  free(v->scratch);
  v->scratch = NULL;
}

__attribute__((noinline)) static void empty(struct store *s) {
  struct item *i = s->first;
  s->first = NULL;
  while (i) {
    struct item *next = i->next;
    free(i->name);
    free(i);
    i = next;
  }
}

// What `context` leads to was a store's, not anything.
// CHECK-NOT: from_context:
int from_context(void *context) {
  struct store *s = context;
  if (s->view)
    clear(s->view);
  return s->seen;
}

// `v->text` leads to no struct.
// CHECK-NOT: kept_text:
void show(struct view *v, const struct item *i);
size_t kept_text(struct view *v) {
  struct item mine = {0};
  mine.name = strdup("mine");
  if (!mine.name)
    return 0;
  show(v, &mine);
  const char *name = mine.name;
  clear(v);
  size_t n = strlen(name);
  free(mine.name);
  return n;
}

// Another way to the same store.
// CHECK: from_other:
size_t from_other(void *context) {
  struct store *s = context;
  struct item *i = s->first;
  if (!i || !i->name || !s->other)
    return 0;
  empty(s->other);
  return i->name ? strlen(i->name) : 0;
}
