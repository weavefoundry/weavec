// RFC 0061 §2: a function or a global that several files declare for
// themselves gets its annotation on every declaration, whichever unit shows
// what it is, so that the units agree at the link.
// RUN: rm -rf %t && mkdir -p %t && cp %S/Inputs/declared-twice/* %t/
// RUN: cd %t && %weavec fix . -- -std=gnu11 | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --check-prefix=HEADER < %t/names.h
// RUN: FileCheck %s --check-prefix=MAIN < %t/main.c
// RUN: cd %t && %weavec check . -- -std=gnu11 | FileCheck %s --check-prefix=CHECK
// RUN: cd %t && %weavec_cc -std=gnu11 -O1 main.c names.c -o prog && ./prog
// FIX: weavec: fix: nothing is left
// HEADER: extern char *WEAVEC_OWNED current;
// HEADER: char *WEAVEC_OWNED name_copy(const char *text);
// HEADER: void name_drop(char *WEAVEC_OWNED text);
// MAIN: extern char *WEAVEC_OWNED current;
// MAIN: extern char *WEAVEC_OWNED name_copy(const char *text);
// MAIN: void name_drop(char *WEAVEC_OWNED);
// MAIN: void name_set(char *WEAVEC_OWNED text);
// CHECK: weavec: no errors
