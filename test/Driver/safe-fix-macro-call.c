// The fixer writes over nothing that a macro's body, or its argument, says:
// neither is the text at the call (the libyaml trial: `if (!STACK_INIT(…))`
// became `if (!items.top)`, and the allocation was gone).
// RUN: rm -rf %t && mkdir -p %t && cp %s %t/f.c
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix f.c
// RUN: FileCheck %s --input-file=%t/f.c
#include <stdlib.h>

struct ctx {
  int error;
};
#define STACK_INIT(c, stack, type)                                             \
  (((stack).start = (type)malloc(16 * sizeof(*(stack).start)))                 \
       ? ((stack).top = (stack).start, (stack).end = (stack).start + 16, 1)    \
       : ((c)->error = 1, 0))
#define STACK_DEL(c, stack)                                                    \
  (free((stack).start), (stack).start = (stack).top = (stack).end = 0,         \
   (c)->error = 0)
struct node {
  char *tag;
  struct {
    int *start;
    int *end;
    int *top;
  } items;
};
#define NODE_INIT(node, node_tag, node_items_start, node_items_end)            \
  ((node).tag = (node_tag), (node).items.start = (node_items_start),           \
   (node).items.end = (node_items_end), (node).items.top = (node_items_start))
int node_init(struct ctx *c, struct node *n, char *tag) {
  struct {
    int *start;
    int *end;
    int *top;
  } items = {NULL, NULL, NULL};
  struct node node;
  // CHECK: if (!STACK_INIT(c, items, int *))
  if (!STACK_INIT(c, items, int *))
    goto error;
  // CHECK: NODE_INIT(node, tag, items.start, items.end);
  NODE_INIT(node, tag, items.start, items.end);
  *n = node;
  return 1;
error:
  STACK_DEL(c, items);
  free(tag);
  return 0;
}
void node_delete(struct ctx *c, struct node *n) {
  STACK_DEL(c, n->items);
  free(n->tag);
}
