// RFC 0063: what WEAVEC_OWNED_IF says, broken by the function, by a caller,
// and by a declaration.
// RUN: not %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 %s 2>&1 | FileCheck %s --implicit-check-not=error:
#include <stdbool.h>
#include <stdlib.h>
#include <weavec.h>

struct item {
  struct item *WEAVEC_OWNED next;
  int value;
};
struct list {
  struct item *WEAVEC_OWNED head;
};
int list_add(struct list *l, struct item *WEAVEC_OWNED_IF(return == 0) it);
int make(char *WEAVEC_OWNED_IF(return == 0) *out);

// The function.
int keeps(struct list *l, struct item *WEAVEC_OWNED_IF(return == 0) it) {
  if (l->head)
    // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: returning 0 while 'it' may still own its block, which 'WEAVEC_OWNED_IF(return == 0)' says that the function took [weavec-safe:owner-leak]
    return 0;
  l->head = it;
  return 0;
}
int gone(struct list *l, struct item *WEAVEC_OWNED_IF(return == 0) it) {
  if (l->head) {
    free(it);
    // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: returning a negative number after 'it' was released by 'free', and 'WEAVEC_OWNED_IF(return == 0)' leaves it to the caller then [weavec-safe:owner-moved]
    return -1;
  }
  l->head = it;
  return 0;
}
int leaves(int n, char *WEAVEC_OWNED_IF(return == 0) *out) {
  *out = malloc(4);
  if (n)
    // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: returning a negative number while '*out' may own a block, and with 'WEAVEC_OWNED_IF(return == 0)' the caller does not look for one then [weavec-safe:owner-leak]
    return -1;
  return 0;
}
int fills(struct list *l, struct item *WEAVEC_OWNED_IF(return == 0) it) {
  if (l->head) {
    it->next = calloc(1, sizeof *it);
    // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: returning a positive number while 'it->next' may own a block, and with 'WEAVEC_OWNED_IF(return == 0)' the caller does not look for one then [weavec-safe:owner-leak]
    return 1;
  }
  l->head = it;
  return 0;
}

// Its callers.
int untested(struct list *l) {
  struct item *it = calloc(1, sizeof *it);
  if (!it)
    return -1;
  list_add(l, it);
  // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: returning while 'it' may still own its block, which 'list_add' takes only with some results [weavec-safe:owner-leak]
  return 0;
}
int other_way(struct list *l) {
  struct item *it = calloc(1, sizeof *it);
  if (!it)
    return -1;
  if (list_add(l, it) == 0) {
    // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'it' is used after it was moved to 'list_add' [weavec-safe:owner-moved]
    free(it);
    return 0;
  }
  // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: returning while 'it' may still own its block [weavec-safe:owner-leak]
  return -1;
}
int nameless(struct list *l) {
  // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'list_add' does not take the block of 'calloc(1, sizeof(struct item))' with some results, and nothing owns it then [weavec-safe:owner-leak]
  return list_add(l, calloc(1, sizeof(struct item)));
}
int not_released(void) {
  char *text = NULL;
  if (make(&text) != 0)
    return -1;
  // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: returning while 'text' may still own its block [weavec-safe:owner-leak]
  return 0;
}

// Declarations.
// CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'return == 7' is not a condition of WEAVEC_OWNED_IF [weavec-safe:bad-annotation]
int number(struct item *WEAVEC_OWNED_IF(return == 7) it);
// CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'ok' is not a condition of WEAVEC_OWNED_IF [weavec-safe:bad-annotation]
int other(int ok, struct item *WEAVEC_OWNED_IF(ok) it);
// CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: WEAVEC_OWNED_IF is over a result that is a number or a pointer, and the function returns 'void' [weavec-safe:bad-annotation]
void nothing(struct item *WEAVEC_OWNED_IF(return == 0) it);
struct holder {
  // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: WEAVEC_OWNED_IF says when a function takes or leaves a block, and is for a parameter or what one points to [weavec-safe:bad-annotation]
  struct item *WEAVEC_OWNED_IF(return == 0) held;
};
// CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'list_add' takes the block of parameter 2 with other results, and the type of the function pointer it is given to says otherwise [weavec-safe:owner-source]
int (*adds)(struct list *, struct item *WEAVEC_OWNED_IF(return != 0)) = list_add;
// CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'list_add' takes the block of parameter 2 with other results, and the type of the function pointer it is given to says otherwise [weavec-safe:owner-source]
int (*takes)(struct list *, struct item *WEAVEC_OWNED) = list_add;
// CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'realloc' takes the block of parameter 1 with other results, and the type of the function pointer it is given to says otherwise [weavec-safe:owner-source]
void *WEAVEC_OWNED (*grows)(void *WEAVEC_OWNED_IF(!return), size_t) = realloc;
