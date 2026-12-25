// A release after a call that took the owner, whatever it returned: the note
// says who releases it, and `weavec fix` removes the second release.
// RUN: rm -rf %t && mkdir -p %t && cp %s %t/again.c
// RUN: not %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 %t/again.c 2>&1 | FileCheck %s --check-prefix=NOTE
// RUN: %weavec fix %t/again.c -- | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --check-prefix=FIXED < %t/again.c
// FIX: weavec: fix: 1 edit in 1 file; 2 errors before, 1 after
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
struct list { char *WEAVEC_OWNED items[8]; int n; };
int push(struct list *l, char *WEAVEC_OWNED text);
int add(struct list *l, const char *text) {
  char *WEAVEC_OWNED copy = strdup(text);
  if (!copy)
    return -1;
  // NOTE: error: 'copy' is used after it was moved to 'push' [weavec-safe:owner-moved]
  // NOTE: note: fix (likely): remove 'free(copy);'; 'push' releases it, whatever it returns
  // FIXED: if (push(l, copy) != 0) {
  // FIXED-NEXT: return -1;
  // FIXED-NEXT: }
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
