// RFC 0061 amendment: the fix that clears a place whose block was moved out is
// certain only where nothing after it reads the place: 'stack = NULL;' before
// 'stack = stack->next' made every pop read through null. What still reads the
// place reads it from the local that took the block.
// RUN: not %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 -fdiagnostics-parseable-fixits %s 2>&1 | FileCheck %s
// RUN: rm -rf %t && mkdir -p %t && cp %s %t/f.c
// RUN: %weavec fix %t/f.c
// RUN: FileCheck %s --check-prefix=AFTER < %t/f.c
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct node { int v; struct node *WEAVEC_OWNED next; };
struct stack { struct node *WEAVEC_OWNED top; };
static struct node *WEAVEC_OWNED all;
void print(const struct stack *s);

void pop_global(void) {
  struct node *WEAVEC_OWNED n;
  n = all;
  if (n == NULL)
    return;
  all = all->next;
  free(n);
}
// CHECK: fix-moved-reads.c:[[@LINE-6]]:7: error: 'all' is moved out and still holds the pointer [weavec-safe:owner-slot]
// CHECK: fix-moved-reads.c:[[@LINE-4]]:9: note: fix (certain): write 'n->next' here: 'n' has the block
// CHECK-NOT: write 'all = NULL
// AFTER-LABEL: void pop_global(void)
// AFTER: n = all;
// AFTER-NEXT: all = NULL;
// AFTER-NEXT: if (n == NULL)
// AFTER: all = n->next;

void pop(struct stack *s) {
  struct node *WEAVEC_OWNED n = s->top;
  if (n == NULL)
    return;
  s->top = s->top->next;
  free(n);
}
// CHECK: fix-moved-reads.c:[[@LINE-3]]:12: error: 's->top' is used after it was moved into 'n' [weavec-safe:owner-moved]
// CHECK: fix-moved-reads.c:[[@LINE-4]]:12: note: fix (certain): write 'n' here: 'n' has the block
// AFTER-LABEL: void pop(struct stack *s)
// AFTER: struct node *WEAVEC_OWNED n = s->top;
// AFTER-NEXT: if (n == NULL)
// AFTER: s->top = n->next;

// (Where a function of the program may read it, the reader says.)
void shown(struct stack *s) {
  struct node *WEAVEC_OWNED n = s->top;
  print(s);
  if (n != NULL)
    printf("%d\n", n->v);
  free(n);
}
// CHECK: 's->top'
// CHECK: note: choice: write 's->top = NULL;' next, once nothing after it reads 's->top'
// AFTER-LABEL: void shown(struct stack *s)
// AFTER-NOT: {{^}}  s->top = NULL
// AFTER: print(s);
// AFTER-NOT: {{^}}  s->top = NULL
// AFTER-LABEL: int main

int main(void) { return 0; }
