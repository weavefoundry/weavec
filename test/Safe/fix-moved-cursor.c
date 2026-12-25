// RFC 0061 §4: an owner moved through a cursor is assigned null as the
// statement that moved it writes it (`e->name`), not by the pointer the cursor
// started from: `head->name = NULL` clears another node's.
// RUN: not %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 %s 2>&1 | FileCheck %s --implicit-check-not='head->name = NULL'
#include <stdlib.h>
#include <weavec.h>

struct node {
  struct node *WEAVEC_OWNED next;
  char *WEAVEC_OWNED name;
  char *WEAVEC_OWNED other;
};
char *WEAVEC_OWNED change(char *WEAVEC_OWNED s);

void rename_all(struct node *head) {
  for (struct node *e = head; e != NULL; e = e->next)
    if (e->name != NULL)
      e->other = change(e->name);
}
// CHECK: 'head->name' is left moved when 'rename_all' returns
// CHECK-NEXT: }
// CHECK: write 'e->name = NULL;' next
// CHECK: 'e->name' is moved out and still holds the pointer
// CHECK: write 'e->name = NULL;' next

// By the name itself, where the statement says it.
void rename_one(struct node *first) {
  free(first->other);
  first->other = change(first->name);
}
// CHECK: 'first->name' is left moved when 'rename_one' returns
// CHECK: write 'first->name = NULL;' next
