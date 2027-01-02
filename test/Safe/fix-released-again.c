// A release after a call that took the owner, whatever it returned: the note
// says who releases it. `weavec fix` removes the second release only if the
// file that has the function shows that it releases what it does not take
// (RFC 0063 §5): it may as well be missing a WEAVEC_OWNED_IF.
// RUN: rm -rf %t && split-file %s %t
// RUN: not %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 %t/again.c 2>&1 | FileCheck %s --check-prefix=NOTE
// RUN: %weavec fix %t/again.c -- | FileCheck %s --check-prefix=ALONE
// RUN: FileCheck %s --check-prefix=KEPT < %t/again.c
// RUN: %weavec fix %t/again.c %t/push.c -- | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --check-prefix=FIXED < %t/again.c
// ALONE: 2 errors before, 2 after
// FIX: 2 errors before, 1 after
// KEPT: if (push(l, copy) != 0) {
// KEPT-NEXT: free(copy);
// FIXED: if (push(l, copy) != 0) {
// FIXED-NEXT: return -1;
// FIXED-NEXT: }
//--- list.h
#ifndef LIST_H
#define LIST_H
#include <weavec.h>
struct list { char *WEAVEC_OWNED items[8]; int n; };
int push(struct list *l, char *WEAVEC_OWNED text);
#endif
//--- push.c
#include "list.h"
#include <stdlib.h>
int push(struct list *l, char *WEAVEC_OWNED text) {
  if (l->n < 0 || l->n >= 8) {
    free(text);
    return -1;
  }
  free(l->items[l->n]);
  l->items[l->n++] = text;
  return 0;
}
//--- again.c
#include "list.h"
#include <stdlib.h>
#include <string.h>
int add(struct list *l, const char *text) {
  char *WEAVEC_OWNED copy = strdup(text);
  if (!copy)
    return -1;
  // NOTE: error: 'copy' is used after it was moved to 'push' [weavec-safe:owner-moved]
  // NOTE: note: choice: remove 'free(copy);'; 'push' releases it, whatever it returns
  if (push(l, copy) != 0) {
    free(copy);
    return -1;
  }
  return 0;
}
// A read is no release.
char first(struct list *l, char *WEAVEC_OWNED text) {
  push(l, text);
  // NOTE: error: 'text' is used after it was moved to 'push' [weavec-safe:owner-moved]
  // NOTE: note: choice: declare it 'char *WEAVEC_ESCAPES WEAVEC_OWNED text' if 'push' always keeps it below another argument
  return *text;
}
