// RFC 0041 amendment 29: a function that takes a format and does not say so
// is an error of the rule `variadic`, and `weavec fix` writes the attribute
// Clang names, on the first declaration, which every caller sees. That is one
// error: the function's own calls and its callers are read as if it were
// there. The functions that pass their arguments on then need nothing more.
// RUN: rm -rf %t && mkdir -p %t && cp %S/Inputs/fix-format.c %t/source.c && cp %S/Inputs/fix-format.h %t/
// RUN: cd %t && not %weavec check source.c 2>&1 | FileCheck %s --check-prefix=CHECK
// RUN: cd %t && %weavec fix source.c 2>&1 | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --check-prefix=SOURCE < %t/source.c
// RUN: FileCheck %s --check-prefix=HEADER < %t/fix-format.h
// RUN: cd %t && %weavec_cc -fweavec-safe -O2 source.c -o prog && ./prog | FileCheck %s --check-prefix=OUT
// RUN: cd %t && %weavec_cc -fweavec-safe -O2 -fweavec-safe-checks=full source.c -o full && ./full | FileCheck %s --check-prefix=OUT
//
// A caller that gives other arguments is told so after that.
// RUN: cd %t && sed 's/"hello"/42/' source.c > wrong.c
// RUN: cd %t && not %weavec_cc -fweavec-safe -fsyntax-only wrong.c 2>&1 | FileCheck %s --check-prefix=WRONG
//
// CHECK: 'format' is a format, and nothing compares it with the arguments that the callers of 'append' give [weavec-safe:variadic]
// CHECK: fix (certain): declare 'append' with '__attribute__((format(printf, 2, 3)))'
// CHECK: the callers of 'message' give [weavec-safe:variadic]
// CHECK: fix (certain): declare 'message' with '__attribute__((format(printf, 1, 0)))'
// CHECK-NOT: 'append' is variadic
// FIX: round 1: 3 edits in 1 file (2 certain, 1 likely); 1 error after
// FIX: round 2: 1 edit in 1 file (1 certain, 0 likely); no errors after
// SOURCE: {{^}}void append(struct text *t, const char *format, ...) {
// SOURCE: {{^}}void message(const char *format, va_list arguments) {
// SOURCE: {{^}}__attribute__((format(printf, 1, 2))) static void say(const char *format, ...) {
// HEADER: {{^}}__attribute__((format(printf, 2, 3))) void append(
// HEADER: {{^}}__attribute__((format(printf, 1, 0))) void message(
// OUT: hello 42-x, 10 bytes
// WRONG: format specifies type 'char *' but the argument has type 'int'
