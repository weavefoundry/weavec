// RFC 0061 amendment 32: `a = a->next;`, where the link still owns the rest:
// the fix reads the link before it clears it.
// RUN: rm -rf %t && mkdir -p %t && cp %s %t/step.c
// RUN: cd %t && %weavec fix step.c -- | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --check-prefix=FIXED < %t/step.c
// RUN: cd %t && %weavec check step.c -- | FileCheck %s --check-prefix=CLEAN
// FIX: 0 after
// CLEAN: no errors
#include <stdlib.h>
#include <weavec.h>

struct node {
  int value;
  struct node *WEAVEC_OWNED next;
};

struct node *WEAVEC_OWNED merge(struct node *WEAVEC_OWNED a,
                                struct node *WEAVEC_OWNED b) {
  struct node head = {0};
  struct node *tail = &head;
  while (a && b) {
    if (a->value <= b->value) {
      // FIXED: tail->next = a;
      // FIXED-NEXT: struct node *next = a->next;
      // FIXED-NEXT: a->next = NULL;
      // FIXED-NEXT: a = next;
      tail->next = a;
      a = a->next;
    } else {
      tail->next = b;
      b = b->next;
    }
    tail = tail->next;
  }
  tail->next = a ? a : b;
  return head.next;
}
