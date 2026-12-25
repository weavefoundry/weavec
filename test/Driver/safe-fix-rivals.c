// RFC 0061 §2: of the places that hold one block, one owns it: the one it is
// taken from. A tail pointer stays a reference, in a struct and in locals, and
// a parameter that is taken over is neither WEAVEC_LIFETIMEBOUND nor
// WEAVEC_ESCAPES.
// RUN: rm -rf %t && mkdir -p %t && cp %S/Inputs/rivals/main.c %t/
// RUN: cd %t && %weavec fix main.c
// RUN: FileCheck %s < %t/main.c
// RUN: cd %t && not %weavec check main.c | FileCheck %s --check-prefix=LEFT
// CHECK: struct node *WEAVEC_OWNED next;
// CHECK: struct node *WEAVEC_OWNED head, *tail;
// CHECK: struct node *WEAVEC_OWNED upto(int count) {
// CHECK-NEXT: struct node *WEAVEC_OWNED first = NULL, *last = NULL;
// CHECK: struct node *WEAVEC_OWNED reverse(struct node *WEAVEC_OWNED all) {
// CHECK: struct tree *WEAVEC_OWNED left, *WEAVEC_OWNED right;
// What is left: the rules do not know that an empty tail means an empty head.
// LEFT: error: 'q->head' is assigned over while it may still own its block
// LEFT: error: returning while 'q.head' may still own its block
// LEFT: 2 errors from
