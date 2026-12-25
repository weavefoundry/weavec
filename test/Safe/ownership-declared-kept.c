// RFC 0043 amendment 100: a parameter that is WEAVEC_OWNED WEAVEC_ESCAPES is
// taken and kept below another argument: the caller, in another file, goes on
// using what it gave until something changes what it is below.
//
// RUN: not %weavec_cc -fsyntax-only %s 2>&1 | FileCheck %s \
// RUN:   --implicit-check-not=error:
#include <stdlib.h>
#include <weavec.h>

WEAVEC_SAFE_FILE

struct block {
  int type;
  char *WEAVEC_OWNED text;
  struct block *WEAVEC_OWNED children;
  struct block *last;
  struct block *WEAVEC_OWNED next;
};
extern struct block *WEAVEC_OWNED block_new(int type);
extern void block_free(struct block *WEAVEC_OWNED b);
extern void append(struct block *parent,
                   struct block *WEAVEC_OWNED WEAVEC_ESCAPES child);
extern void take(struct block *parent, struct block *WEAVEC_OWNED child);
extern void clear(struct block *parent);
extern void look(const struct block *parent,
                 struct block *WEAVEC_OWNED WEAVEC_ESCAPES child);

struct block *add(struct block *parent WEAVEC_LIFETIMEBOUND, int type) {
  struct block *b = block_new(type);
  if (!b)
    return NULL;
  append(parent, b);
  b->type = type + 1;
  return b;
}
void nested(struct block *root) {
  struct block *list = add(root, 1);
  if (!list)
    return;
  struct block *item = add(list, 2);
  if (item)
    item->type = 3;
  list->type = 4;
}
void ended(struct block *root) {
  struct block *b = block_new(1);
  if (!b)
    return;
  append(root, b);
  clear(root);
  // CHECK: :[[#@LINE+1]]:3: error: 'b' {{.*}} [weavec-safe:stale-borrow]
  b->type = 2;
}
void twice(struct block *root) {
  struct block *b = block_new(1);
  if (!b)
    return;
  append(root, b);
  // CHECK: :[[#@LINE+1]]:14: error: 'b' {{.*}} [weavec-safe:owner-moved]
  block_free(b);
}
// It says nothing without the second annotation.
void taken(struct block *root) {
  struct block *b = block_new(1);
  if (!b)
    return;
  take(root, b);
  // CHECK: :[[#@LINE+1]]:3: error: 'b' is used after it was moved to 'take' [weavec-safe:owner-moved]
  b->type = 2;
}
// Nor where no argument can keep the block.
void nowhere(struct block *root) {
  struct block *b = block_new(1);
  if (!b)
    return;
  look(root, b);
  // CHECK: :[[#@LINE+1]]:3: error: 'b' is used after it was moved to 'look' [weavec-safe:owner-moved]
  b->type = 2;
}

// The file that defines the function shows it.
void append(struct block *parent,
            struct block *WEAVEC_OWNED WEAVEC_ESCAPES child) {
  if (parent->last)
    parent->last->next = child;
  else
    parent->children = child;
  parent->last = child;
}
void push(struct block *parent,
          struct block *WEAVEC_ESCAPES WEAVEC_OWNED child) {
  child->next = parent->children;
  parent->children = child;
}
// CHECK: :[[#@LINE+2]]:63: error: 'child' is declared WEAVEC_OWNED WEAVEC_ESCAPES, and is not below another parameter on every path when 'some' returns [weavec-safe:escape]
void some(struct block *parent,
          struct block *WEAVEC_OWNED WEAVEC_ESCAPES           child) {
  if (parent->type)
    block_free(child);
  else
    push(parent, child);
}
static struct block *WEAVEC_OWNED all;
// CHECK: :[[#@LINE+2]]:63: error: 'child' is declared {{.*}} when 'global' returns [weavec-safe:escape]
void global(struct block *parent,
            struct block *WEAVEC_OWNED WEAVEC_ESCAPES         child) {
  child->type = parent->type;
  block_free(all);
  all = child;
}
// CHECK: :[[#@LINE+2]]:63: error: 'child' is declared {{.*}} when 'with_some' returns [weavec-safe:escape]
int with_some(struct block *parent,
              struct block *WEAVEC_OWNED WEAVEC_ESCAPES       child) {
  if (parent->type) {
    block_free(child);
    return -1;
  }
  push(parent, child);
  return 0;
}
// CHECK: :[[#@LINE+2]]:63: error: 'child' is declared {{.*}} when 'then_gone' returns [weavec-safe:escape]
void then_gone(struct block *parent,
               struct block *WEAVEC_OWNED WEAVEC_ESCAPES      child) {
  push(parent, child);
  clear(parent);
}
