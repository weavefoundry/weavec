// RFC 0061 §2: a function given to a pointer that takes or returns blocks: the
// pointer's type says so, where it is written (a member, a parameter, a
// typedef), and so do the calls' arguments. A parameter that is kept
// (WEAVEC_ESCAPES) and is given a new block is an owner instead.
// RUN: rm -rf %t && mkdir -p %t && cp %S/Inputs/callbacks/main.c %t/
// RUN: cd %t && %weavec fix main.c | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --check-prefix=AFTER < %t/main.c
// RUN: cd %t && not %weavec check main.c | FileCheck %s --check-prefix=LEFT
// FIX: 8 errors before, 3 after
// AFTER: typedef char *WEAVEC_OWNED (*make_fn)(int n);
// AFTER: void *WEAVEC_OWNED data;{{$}}
// AFTER: void (*destroy)(void *WEAVEC_OWNED data);{{$}}
// AFTER: void (*visit)(const void *data);{{$}}
// AFTER: static const make_fn makers[] = {make};
// AFTER: struct list *WEAVEC_OWNED list_new(void (*destroy)(void *WEAVEC_OWNED data)) {
// AFTER: int list_push(struct list *l, void *WEAVEC_OWNED data) {
// AFTER: void print(char *text) {
// What is left are the program's own leaks: `list_push` keeps nothing when it
// fails, and `destroy` may be null.
// LEFT: error: returning while 'data' may still own its block
// LEFT: error: 'n->data' may still own its block when 'n' is released
// LEFT: error: the result of 'make' owns a block and is not kept in an owner
// LEFT: 3 errors
