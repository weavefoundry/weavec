// RFC 0043 amendment 23, RFC 0061 §2: where what a pointer points to is an
// owner on one side only, the other side's declaration is the fix, as many
// pointers down.
// RUN: rm -rf %t && mkdir -p %t && cp %s %t/f.c
// RUN: not %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 %s 2>&1 | FileCheck %s --check-prefix=NOTE
// RUN: %weavec fix %t/f.c -- | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --check-prefix=FIXED < %t/f.c
#include <stdlib.h>
#include <weavec.h>

// FIX: 0 after

struct entry { int id; };
struct entry *WEAVEC_OWNED entry_new(int id);
static void drop(struct entry *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(count) list, int count) {
  for (int i = 0; i < count; i++) {
    free(list[i]);
    list[i] = NULL;
  }
  free(list);
}

// NOTE: error: parameter 1 of 'drop' points to owners, and what 'made(2)' points to are references
// NOTE: note: fix (likely): declare it 'struct entry *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) made'; what it points to goes to an owner here
// FIXED: struct entry *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) made(int n);
struct entry **WEAVEC_OWNED WEAVEC_COUNTED_BY(n) made(int n);
void all(void) {
  drop(made(2), 2);
}

// FIXED: void clear(struct entry *WEAVEC_OWNED *WEAVEC_COUNTED_BY(n) list, int n);
void clear(struct entry **WEAVEC_COUNTED_BY(n) list, int n);
struct table { struct entry *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) all; int n; };
void reset(struct table *t) {
  clear(t->all, t->n);
}
