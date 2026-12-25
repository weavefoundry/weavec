// RFC 0043 amendment 48: a list taken out of its place first, and walked by a
// local without an annotation, is released node by node, with `free` or with a
// function of the program.
// RUN: %weavec_cc -DACCEPT -fweavec-safe -fsyntax-only %s
// RUN: %weavec_cc -DACCEPT -fno-builtin -fweavec-safe -fsyntax-only %s
// RUN: not %weavec_cc -fweavec-safe -fsyntax-only -ferror-limit=0 %s 2>&1 | FileCheck %s
#include <stdlib.h>
#include <weavec.h>

struct entry {
  int key;
  char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED name;
  struct entry *WEAVEC_OWNED next;
};
struct list {
  struct entry *WEAVEC_OWNED head;
};
struct map {
  struct entry *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(count) slots;
  size_t count;
};
void entry_free(struct entry *WEAVEC_OWNED e);
extern struct map all;

#ifdef ACCEPT
void stolen(struct list *l) {
  struct entry *e = l->head;
  l->head = NULL;
  while (e) {
    struct entry *next = e->next;
    free(e->name);
    free(e);
    e = next;
  }
}
void stolen_function(struct map *m) {
  for (size_t i = 0; i < m->count; i++) {
    struct entry *e = m->slots[i];
    m->slots[i] = NULL;
    while (e) {
      struct entry *next = e->next;
      e->next = NULL;
      entry_free(e);
      e = next;
    }
  }
}
// The slot is cleared after the loop, which cannot see it.
void cleared_after(struct map *m) {
  for (size_t i = 0; i < m->count; i++) {
    for (struct entry *e = m->slots[i], *next; e; e = next) {
      next = e->next;
      e->next = NULL;
      entry_free(e);
    }
    m->slots[i] = NULL;
  }
}
// Each node goes to another list.
void reversed(struct list *l) {
  struct entry *e = l->head;
  l->head = NULL;
  while (e) {
    struct entry *next = e->next;
    e->next = l->head;
    l->head = e;
    e = next;
  }
}
#else
void stopped(struct list *l, int key) {
  struct entry *e = l->head;
  l->head = NULL;
  while (e) {
    struct entry *next = e->next;
    int last = e->key == key;
    free(e->name);
    free(e);
    if (last)
      // CHECK: [[@LINE+1]]:{{[0-9]+}}: error: returning while 'next' may still own its block [weavec-safe:owner-leak]
      return;
    e = next;
  }
}
void kept(struct list *l) {
  struct entry *e = l->head;
  l->head = NULL;
  while (e) {
    struct entry *next = e->next;
    e->next = NULL;
    if (e->key)
      entry_free(e);
    // CHECK: [[@LINE+1]]:{{[0-9]+}}: error: 'e' is assigned over while it may still own its block [weavec-safe:owner-leak]
    e = next;
  }
}
void twice(struct list *l) {
  struct entry *e = l->head;
  l->head = NULL;
  while (e) {
    struct entry *next = e->next;
    free(e->name);
    free(e);
    e = next;
    // CHECK: [[@LINE+1]]:{{[0-9]+}}: error: 'next' is given up again after it was moved into 'e' [weavec-safe:owner-moved]
    free(next);
  }
}
int read_after(struct list *l) {
  struct entry *e = l->head;
  l->head = NULL;
  int sum = 0;
  while (e) {
    struct entry *next = e->next;
    free(e->name);
    free(e);
    // CHECK: [[@LINE+1]]:{{[0-9]+}}: error: 'e' is used after it was released by 'free' [weavec-safe:owner-moved]
    sum += e->key;
    e = next;
  }
  return sum;
}
// The list is still there on the other path.
void sometimes(struct list *l, int clear) {
  struct entry *e = l->head;
  if (clear)
    l->head = NULL;
  while (e) {
    // CHECK: [[@LINE+1]]:{{[0-9]+}}: error: 'e' owns its block on some paths that lead here and only borrows one on others [weavec-safe:owner-moved]
    struct entry *next = e->next;
    free(e->name);
    free(e);
    e = next;
  }
}
// `entry_free` may see a global.
void global_slot(size_t i) {
  if (i >= all.count)
    return;
  // CHECK: [[@LINE+2]]:{{[0-9]+}}: error: 'all.slots[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]
  // CHECK: note: assign it in the next statement: 'all.slots[i] = NULL;'
  for (struct entry *e = all.slots[i], *next; e; e = next) {
    next = e->next;
    e->next = NULL;
    entry_free(e);
  }
  all.slots[i] = NULL;
}
#endif
