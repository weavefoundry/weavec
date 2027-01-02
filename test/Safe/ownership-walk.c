// RFC 0043 amendment 41: a loop that starts with the block of a slot clears the
// slot first in its body; and a local found null at the end of a loop says
// nothing of the place it started from.
// RUN: %weavec_cc -fweavec-safe -fsyntax-only -DACCEPTED %s
// RUN: not %weavec_cc -fweavec-safe -fsyntax-only -ferror-limit=0 %s 2>&1 | FileCheck %s
#include <stdlib.h>
#include <weavec.h>

struct node {
  struct node *WEAVEC_OWNED next;
  int value;
};
struct list {
  struct node *WEAVEC_OWNED head;
};
struct map {
  struct node *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(count) slots;
  size_t count;
};
void node_free(struct node *WEAVEC_OWNED n);

#ifdef ACCEPTED
void map_clear(struct map *m) {
  for (size_t i = 0; i < m->count; i++)
    for (struct node *WEAVEC_OWNED e = m->slots[i], *WEAVEC_OWNED next; e; e = next) {
      m->slots[i] = NULL;
      next = e->next;
      e->next = NULL;
      node_free(e);
    }
}
void slot_clear(struct map *m, size_t i) {
  struct node *WEAVEC_OWNED e, *WEAVEC_OWNED next;
  for (e = m->slots[i]; e != NULL; e = next) {
    m->slots[i] = NULL;
    next = e->next;
    e->next = NULL;
    node_free(e);
  }
}
// Two locals in one declaration.
void slot_drain(struct map *m, size_t i) {
  struct node *WEAVEC_OWNED e = m->slots[i], *WEAVEC_OWNED next;
  m->slots[i] = NULL;
  while (e) {
    next = e->next;
    e->next = NULL;
    node_free(e);
    e = next;
  }
}
void list_clear(struct list *l) {
  for (struct node *WEAVEC_OWNED e = l->head, *WEAVEC_OWNED next; e; e = next) {
    next = e->next;
    e->next = NULL;
    node_free(e);
  }
  l->head = NULL;
}
// (Null where it was taken: the place held null.)
int first(struct list *l) {
  struct node *WEAVEC_OWNED e = l->head;
  if (!e)
    return 0;
  l->head = e->next;
  e->next = NULL;
  int value = e->value;
  node_free(e);
  return value;
}
#else

void left_by_loop(struct list *l) {
  struct node *WEAVEC_OWNED e = l->head;
  while (e) {
    struct node *WEAVEC_OWNED next = e->next;
    e->next = NULL;
    node_free(e);
    e = next;
  }
}
// CHECK: [[@LINE-1]]:1: error: 'l->head' is left moved when 'left_by_loop' returns [weavec-safe:owner-moved]
// CHECK: note: fix (certain): write 'l->head = NULL;' next

void left_by_for(struct list *l) {
  for (struct node *WEAVEC_OWNED e = l->head, *WEAVEC_OWNED next; e; e = next) {
    next = e->next;
    e->next = NULL;
    node_free(e);
  }
}
// CHECK: [[@LINE-1]]:1: error: 'l->head' is left moved when 'left_by_for' returns [weavec-safe:owner-moved]
// CHECK: note: fix (certain): write 'l->head = NULL;' after the loop

void not_cleared(struct map *m, size_t i) {
  // CHECK: [[@LINE+1]]:{{[0-9]+}}: error: 'm->slots[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]
  for (struct node *WEAVEC_OWNED e = m->slots[i], *WEAVEC_OWNED next; e; e = next) {
    next = e->next;
    e->next = NULL;
    node_free(e);
  }
  // CHECK: note: fix (certain): write 'm->slots[i] = NULL;' after the loop
}
void not_cleared_plain(struct map *m, size_t i) {
  // CHECK: [[@LINE+1]]:{{[0-9]+}}: error: 'm->slots[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]
  for (struct node *e = m->slots[i], *next; e; e = next) {
    next = e->next;
    e->next = NULL;
    node_free(e);
  }
  // CHECK: note: fix (certain): write 'm->slots[i] = NULL;' after the loop
}
int not_cleared_leaves(struct map *m, size_t i, int value) {
  // CHECK: [[@LINE+1]]:{{[0-9]+}}: error: 'm->slots[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]
  for (struct node *WEAVEC_OWNED e = m->slots[i], *WEAVEC_OWNED next; e; e = next) {
    // CHECK: note: fix (certain): write 'm->slots[i] = NULL;' first in the loop
    next = e->next;
    e->next = NULL;
    int last = e->value;
    node_free(e);
    if (last == value) {
      node_free(next);
      return 1;
    }
  }
  return 0;
}
// The loop's body need not run.
void other_condition(struct map *m, size_t i, int times) {
  struct node *WEAVEC_OWNED e;
  // CHECK: [[@LINE+1]]:{{[0-9]+}}: error: 'm->slots[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]
  for (e = m->slots[i]; times > 0; times--)
    m->slots[i] = NULL;
  node_free(e);
}
void read_first(struct map *m, size_t i) {
  // CHECK: [[@LINE+1]]:{{[0-9]+}}: error: 'm->slots[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]
  for (struct node *WEAVEC_OWNED e = m->slots[i]; e; e = NULL) {
    node_free(e);
    if (m->slots[i]->value)
      continue;
    m->slots[i] = NULL;
  }
}
void twice(struct map *m, size_t i) {
  struct node *WEAVEC_OWNED e = m->slots[i], *WEAVEC_OWNED f = m->slots[i];
  m->slots[i] = NULL;
  // CHECK: [[@LINE+1]]:{{[0-9]+}}: error: 'e' points into what
  node_free(e);
  node_free(f);
}
#endif
