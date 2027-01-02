// RFC 0049: a parameter stored by a compound literal that goes into memory of
// the caller is kept there: `WEAVEC_ESCAPES` is the fix. (In a local, the
// member borrows.)
// RUN: not %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 %s 2>&1 | FileCheck %s
#include <weavec.h>

struct node {
  struct node *parent;
  int depth;
};
void node_init(struct node *n, struct node *parent) {
  // CHECK: [[@LINE+3]]:{{[0-9]+}}: error: 'parent' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]
  // CHECK: [[@LINE-2]]:{{[0-9]+}}: note: fix (certain): declare it 'struct node *WEAVEC_ESCAPES parent'
  // CHECK-NOT: WEAVEC_BORROWED parent
  *n = (struct node){.parent = parent, .depth = 1};
}
struct view {
  const char *at;
  int left;
};
int in_a_local(const char *text, int n) {
  // CHECK: [[@LINE+2]]:{{[0-9]+}}: error: 'text' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]
  // CHECK: note: fix (likely): declare the member 'const char *WEAVEC_BORROWED at', which borrows
  struct view v = (struct view){.at = text, .left = n};
  return v.left;
}
// (A pointer to a WEAVEC_ALIASED object is a reference in a member too: RFC
// 0068.)
struct WEAVEC_ALIASED object {
  int kind;
};
struct slot {
  int n;
  struct object *o;
};
struct slot slot_of(struct object *o) {
  // CHECK: [[@LINE+3]]:{{[0-9]+}}: error: 'o' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]
  // CHECK: [[@LINE-2]]:{{[0-9]+}}: note: fix (certain): declare it 'struct object *WEAVEC_ESCAPES o'
  struct slot s = {1};
  s.o = o;
  return s;
}
