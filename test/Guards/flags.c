// RFC 0043 amendment 123: what a flag says is what the program does: the
// blocks are released once, on each path.
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t && %t | FileCheck %s
// RUN: %weavec_cc -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t.full
// RUN: %t.full | FileCheck %s
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct node {
  struct node *WEAVEC_OWNED next;
  struct node *prev;
  struct node *WEAVEC_OWNED child;
  int value;
};

static size_t shout(const char *text) {
  char small[8];
  char *buffer = small;
  bool heap = false;
  size_t size = strlen(text) + 1;
  if (size > sizeof small) {
    buffer = malloc(size);
    if (!buffer)
      return 0;
    heap = true;
  }
  memcpy(buffer, text, size);
  buffer[0] = '!';
  puts(buffer);
  if (heap)
    free(buffer);
  return size;
}

static bool add(struct node *parent, int value) {
  struct node *n = calloc(1, sizeof *n);
  bool added = false;
  if (!n)
    return false;
  n->value = value;
  if (value >= 0) {
    if (parent->child)
      parent->child->prev = n;
    n->next = parent->child;
    parent->child = n;
    added = true;
  }
  if (!added)
    free(n);
  return added;
}

static struct node *WEAVEC_OWNED detach(struct node *p, struct node *n) {
  if (n != p->child)
    n->prev->next = n->next;
  if (n->next != NULL)
    n->next->prev = n->prev;
  if (n == p->child)
    p->child = n->next;
  n->prev = NULL;
  n->next = NULL;
  return n;
}

int main(void) {
  shout("short");             // CHECK: !hort
  shout("a longer sentence"); // CHECK-NEXT: ! longer sentence
  struct node root = {0};
  for (int i = -1; i < 4; ++i)
    add(&root, i);
  free(detach(&root, root.child->next));
  free(detach(&root, root.child));
  while (root.child) {
    printf("%d ", root.child->value); // CHECK-NEXT: 1 0
    free(detach(&root, root.child));
  }
  puts("");
  return 0;
}
