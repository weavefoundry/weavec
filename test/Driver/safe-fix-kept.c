// RFC 0043 amendment 100, RFC 0061 amendment 20: `append(parent, b); return
// b;`, where another file defines `append`. That file shows that the block is
// below `parent` afterwards, so that the fixer writes what the declaration
// says; without it the fix is a choice.
// RUN: rm -rf %t.one && split-file %s %t.one
// RUN: mv %t.one/taken.h %t.one/tree.h
// RUN: cd %t.one && %weavec fix user.c -- -std=gnu11 | FileCheck %s --check-prefix=ALONE
// RUN: not grep "WEAVEC_OWNED WEAVEC_ESCAPES\|WEAVEC_ESCAPES WEAVEC_OWNED" %t.one/tree.h
// RUN: rm -rf %t && split-file %s %t
// RUN: cd %t && %weavec fix . -- -std=gnu11 | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --check-prefix=TREE < %t/tree.h
// RUN: FileCheck %s --check-prefix=USER < %t/user.c
// RUN: cd %t && %weavec check . -- -std=gnu11 | FileCheck %s --check-prefix=CHECK
// ALONE: with a choice or a withdrawn fix
// FIX: weavec: fix: nothing is left
// TREE: void append(struct block *parent, struct block *{{WEAVEC_ESCAPES WEAVEC_OWNED|WEAVEC_OWNED WEAVEC_ESCAPES}} child);
// USER: static struct block *add(struct block *parent
// CHECK: weavec: no errors
//--- tree.h
#ifndef TREE_H
#define TREE_H
struct block {
  int type;
  struct block *children;
  struct block *last;
  struct block *next;
};
struct block *block_new(int type);
void block_free(struct block *b);
void append(struct block *parent, struct block *child);
#endif
//--- taken.h
#ifndef TREE_H
#define TREE_H
#include <weavec.h>
struct block {
  int type;
  struct block *WEAVEC_OWNED children;
  struct block *last;
  struct block *WEAVEC_OWNED next;
};
struct block *WEAVEC_OWNED block_new(int type);
void block_free(struct block *WEAVEC_OWNED b);
void append(struct block *parent, struct block *WEAVEC_OWNED child);
#endif
//--- tree.c
#include "tree.h"
#include <stdlib.h>
struct block *block_new(int type) {
  struct block *b = calloc(1, sizeof(*b));
  if (b)
    b->type = type;
  return b;
}
void block_free(struct block *b) {
  while (b) {
    struct block *next = b->next;
    block_free(b->children);
    free(b);
    b = next;
  }
}
void append(struct block *parent, struct block *child) {
  if (parent->last)
    parent->last->next = child;
  else
    parent->children = child;
  parent->last = child;
}
//--- user.c
#include "tree.h"
#include <stdio.h>
static struct block *add(struct block *parent, int type) {
  struct block *b = block_new(type);
  if (!b)
    return NULL;
  append(parent, b);
  return b;
}
int main(void) {
  struct block *root = block_new(0);
  if (!root)
    return 1;
  struct block *list = add(root, 1);
  if (list) {
    struct block *item = add(list, 2);
    if (item)
      item->type = 3;
    list->type = 4;
  }
  printf("%d\n", root->children ? root->children->type : -1);
  block_free(root);
  return 0;
}
