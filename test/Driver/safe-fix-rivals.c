// RFC 0061 §2: of the places that hold one block, one owns it: the one it is
// taken from. A tail pointer stays a reference, in a struct and in locals, and
// a parameter that is taken over is neither WEAVEC_LIFETIMEBOUND nor
// WEAVEC_ESCAPES.
// RUN: rm -rf %t && mkdir -p %t && cp %S/Inputs/rivals/main.c %t/
// RUN: cd %t && %weavec fix main.c
// RUN: FileCheck %s < %t/main.c
// RUN: FileCheck %s --check-prefix=CHECK-FIRST < %t/main.c
// RUN: cd %t && not %weavec check main.c | FileCheck %s --check-prefix=LEFT
// CHECK: struct node *WEAVEC_OWNED next;
// CHECK: struct node *WEAVEC_OWNED head, *tail;
// CHECK: struct node *WEAVEC_OWNED upto(int count) {
// CHECK-NEXT: struct node *first = NULL, *last = NULL;
// CHECK: struct node *WEAVEC_OWNED reverse(struct node *WEAVEC_OWNED all) {
// CHECK: struct tree *WEAVEC_OWNED left, *WEAVEC_OWNED right;
// CHECK-FIRST: if (q->head != NULL)
// What is left: the rules do not know that the program took every node out.
// LEFT: error: returning while 'q.head' may still own its block
// LEFT: 1 error from
