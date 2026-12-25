// RFC 0061: the fixes of ownership's errors: WEAVEC_OWNED on what a released,
// returned or stored block comes from, null in what a release left.
// RUN: rm -rf %t && mkdir -p %t && cp %s %t/list.c
// RUN: not %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 %t/list.c 2>&1 | FileCheck %s --check-prefix=NOTE
// RUN: %weavec fix %t/list.c -- | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --check-prefix=FIXED < %t/list.c
// RUN: not %weavec check %t/list.c -- | FileCheck %s --check-prefix=LEFT
// FIX: weavec: fix: 10 edits in 1 file; 4 errors before, 1 after: 0 with a choice or a withdrawn fix, 1 with no fix
#include <stdlib.h>
#include <string.h>

// FIXED: struct node { struct node *WEAVEC_OWNED next; char *WEAVEC_OWNED name; int value; };
struct node { struct node *next; char *name; int value; };
// (A pointer that nothing releases through is a reference.)
// FIXED: struct list { struct node *WEAVEC_OWNED head; struct node *last; };
struct list { struct node *head; struct node *last; };

// NOTE-DAG: 'n' owns a block and 'node_new' does not return an owner [weavec-safe:owner-leak]
// NOTE-DAG: note: fix (likely): declare it 'struct node *WEAVEC_OWNED node_new'; it returns a block that nothing else owns
// FIXED: {{^}}struct node *WEAVEC_OWNED node_new(const char *name) {
struct node *node_new(const char *name) {
  struct node *n = calloc(1, sizeof *n);
  if (n == NULL)
    return NULL;
  // NOTE-DAG: 'strdup' returns an owner and 'n->name' is not one: the block would have no owner [weavec-safe:owner-leak]
  // NOTE-DAG: note: fix (likely): declare it 'char *WEAVEC_OWNED name'; a block with no other owner is stored in it
  n->name = strdup(name);
  return n;
}

// Whoever releases its parameter takes it.
// NOTE-DAG: 'n' is released by 'free' and is not an owner [weavec-safe:owner-source]
// NOTE-DAG: note: fix (certain): declare it 'struct node *WEAVEC_OWNED n'
// FIXED: {{^}}void node_free(struct node *WEAVEC_OWNED n) {
void node_free(struct node *n) {
  free(n->name);
  // The one error left: what 'next' is here is the program's to say.
  // LEFT: 'n->next' may still own its block when 'n' is released [weavec-safe:owner-leak]
  // LEFT: note: release 'n->next' first: 'free(n->next);', or, if it was moved out before, stop when it is not null: 'if (n->next) abort();'
  // LEFT: weavec: 1 error
  free(n);
}

void list_push(struct list *l, const char *name) {
  struct node *n = node_new(name);
  if (n == NULL)
    return;
  n->next = l->head;
  l->head = n;
}

// A local that takes the block out of its owner needs no annotation (RFC 0043
// amendment 34); what the block still holds is cleared.
int list_pop(struct list *l) {
  // FIXED: {{^}}  struct node *n = l->head;
  struct node *n = l->head;
  if (n == NULL)
    return 0;
  const int value = n->value;
  // FIXED: {{^}}  l->head = n->next;
  // FIXED-NEXT: {{^}}  n->next = NULL;
  l->head = n->next;
  node_free(n);
  return value;
}

// (One that only reads is not.)
// FIXED: int list_has(const struct list *l, const char *name) {
// FIXED-NEXT: for (const struct node *n = l->head; n; n = n->next)
int list_has(const struct list *l, const char *name) {
  for (const struct node *n = l->head; n; n = n->next)
    if (strcmp(n->name, name) == 0)
      return 1;
  return 0;
}

// (Its callers are in this file, and know what it leaves.)
// FIXED: void list_clear(struct list *l) {
void list_clear(struct list *l) {
  // FIXED: struct node *WEAVEC_OWNED n = l->head;
  struct node *n = l->head;
  while (n != NULL) {
    // FIXED: struct node *WEAVEC_OWNED next = n->next;
    // FIXED-NEXT: n->next = NULL;
    struct node *next = n->next;
    node_free(n);
    n = next;
  }
  l->head = NULL;
}

int run(void) {
  struct list l = {0};
  list_push(&l, "one");
  list_push(&l, "two");
  const int value = list_pop(&l);
  // (This does not release them, and is not said to.)
  list_push(&l, "three");
  list_clear(&l);
  return value;
}
