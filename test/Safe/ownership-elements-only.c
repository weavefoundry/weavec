// RFC 0043 §3: a function whose only owners are the elements of an array is
// held to the rules too: what it stores there must be an owner.
// RUN: not %weavec_cc -fweavec-safe -fsyntax-only -ferror-limit=0 %s 2>&1 | FileCheck %s
#include <stddef.h>
#include <weavec.h>

struct list {
  char *WEAVEC_OWNED items[2];
  char *plain[2];
  int count;
};
static char *WEAVEC_OWNED table[4];

void put(struct list *l, char *WEAVEC_ESCAPES text) {
  // CHECK: [[@LINE+1]]:{{[0-9]+}}: error: 'l->items[l->count++]' is an owner and 'text' is borrowed for this call [weavec-safe:owner-source]
  l->items[l->count++] = text;
}
void copy(struct list *l, struct list *from) {
  // CHECK: [[@LINE+1]]:{{[0-9]+}}: error: 'l->items[0]' is an owner and 'from->plain[0]' is a reference, not an owner [weavec-safe:owner-source]
  l->items[0] = from->plain[0];
}
void literal(struct list *l) {
  // CHECK: [[@LINE+1]]:{{[0-9]+}}: error: 'l->items[0]' is an owner and a string literal is not a heap block [weavec-safe:owner-source]
  l->items[0] = "x";
}
void global(char *WEAVEC_ESCAPES text) {
  // CHECK: [[@LINE+1]]:{{[0-9]+}}: error: 'table[0]' is an owner and 'text' is borrowed for this call [weavec-safe:owner-source]
  table[0] = text;
}
// CHECK-NOT: error:
void take(struct list *l, char *WEAVEC_OWNED text) { l->items[0] = text; }
void clear(struct list *l) { l->items[0] = NULL; }
