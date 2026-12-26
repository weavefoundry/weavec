// RFC 0056 amendment 57: what a hook with no declared bound allocates is found
// when it runs, where the function that returns it declares one.
// RUN: %weavec_cc -O0 -fweavec-safe %s -o %t.0
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t.2
// RUN: %weavec_cc -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t.full
// RUN: %t.0 | FileCheck %s
// RUN: %t.2 | FileCheck %s
// RUN: %t.full | FileCheck %s
// RUN: not --crash %t.0 short 2>&1 | FileCheck %s --check-prefix=SHORT
// RUN: not --crash %t.2 short 2>&1 | FileCheck %s --check-prefix=SHORT
// RUN: not --crash %t.full short 2>&1 | FileCheck %s --check-prefix=SHORT
// RUN: not --crash %t.2 store 2>&1 | FileCheck %s --check-prefix=STORE
// RUN: not --crash %t.full store 2>&1 | FileCheck %s --check-prefix=STORE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

typedef void *WEAVEC_OWNED (*allocate_t)(size_t size);
static void *WEAVEC_OWNED half(size_t size) { return malloc(size / 2); }
static allocate_t allocate = malloc;

struct node {
  struct node *WEAVEC_OWNED next;
  int value;
};
struct text {
  char *WEAVEC_OWNED WEAVEC_COUNTED_BY(size) bytes;
  size_t size;
};

static void *WEAVEC_OWNED WEAVEC_SIZED_BY(size) my_malloc(size_t size) {
  // SHORT: weavec: {{(bounds-conversion|heap-buffer-overflow)}} at {{.*}}found-bounds-hook.c:[[#@LINE+1]]:{{.*}} 16 bytes
  return allocate(size);
}
static void fill(struct text *text) {
  free(text->bytes);
  // STORE: weavec: {{(bounds-conversion|heap-buffer-overflow)}} at {{.*}}found-bounds-hook.c:{{[0-9]+}}:{{.*}} 40 bytes
  text->bytes = allocate(40);
  text->size = text->bytes != NULL ? 40 : 0;
}

int main(int argc, char **argv) {
  const char *which = argc > 1 ? argv[1] : "";
  if (*which != '\0')
    allocate = half;
  if (strcmp(which, "store") != 0) {
    struct node *node = my_malloc(sizeof *node);
    if (node == NULL)
      return 1;
    node->next = NULL;
    node->value = 1;
    // CHECK: node 1
    printf("node %d\n", node->value);
    free(node);
  }
  struct text text = {0};
  fill(&text);
  if (text.size > 39) {
    text.bytes[39] = 'x';
    // CHECK-NEXT: text x
    printf("text %c\n", text.bytes[39]);
  }
  free(text.bytes);
  return 0;
}
