// RFC 0059 §1: `weavec explain` prints a short page whole, and the beginning
// of a long one with its other parts by number.
// RUN: %weavec explain | FileCheck %s --check-prefix=LIST
// RUN: %weavec explain --help | FileCheck %s --check-prefix=LIST
// RUN: %weavec explain exempt | FileCheck %s --check-prefix=EXEMPT
// RUN: %weavec explain owner-source | FileCheck %s --check-prefix=SHORT
// RUN: %weavec explain weavec-safe:escape | FileCheck %s --check-prefix=LONG
// RUN: %weavec explain escape 3 | FileCheck %s --check-prefix=PART
// RUN: %weavec explain escape all owner-moved | FileCheck %s --check-prefix=ALL
// RUN: %weavec explain escape c++ | FileCheck %s --check-prefix=CXX
// RUN: %weavec explain owner-moved c++ | FileCheck %s --check-prefix=CXX-SHORT
// RUN: %weavec explain raw-owner c++ | FileCheck %s --check-prefix=CXX-ALL
// RUN: not %weavec explain escape 99 2>&1 | FileCheck %s --check-prefix=NONE
// RUN: %weavec explain bad-cast | FileCheck %s --check-prefix=REPORT
// RUN: not %weavec explain borrow 2>&1 | FileCheck %s --check-prefix=UNKNOWN

// LIST: {{^}}  escape{{$}}

// EXEMPT: {{^}}## exempt
// EXEMPT: --allow-exempt=

// SHORT: {{^}}## owner-source
// SHORT: accepted
// SHORT-NOT: more parts

// LONG: {{^}}## escape
// LONG-NOT: {{^}}###
// LONG: This page has more parts:
// LONG-NEXT: {{^}}   1  Pointers to pointers
// LONG-NEXT: {{^}}   2  Functions given to a pointer
// LONG: 'weavec explain escape <number>' prints one, and 'weavec explain escape all' every one.

// PART-NOT: ## escape
// PART: ### The address of a local
// PART-NOT: {{^}}###

// ALL: {{^}}## escape
// ALL: {{^}}### The address of a local
// ALL: {{^}}#### Detached threads
// ALL-NOT: more parts
// ALL: Design: [RFC {{[0-9]+}}](https://weavec.com/rfcs/
// ALL: {{^}}## owner-moved

// What a rule says of C++: its beginning, the part, and that part's parts.
// CXX: {{^}}## escape
// CXX-NOT: {{^}}### The address
// CXX: {{^}}### In C++
// CXX: This page has more parts:
// CXX-NEXT: {{^}}   6    Returning a view of a local
// CXX-SHORT: {{^}}## owner-moved
// CXX-SHORT-NOT: {{^}}### `realloc`
// CXX-SHORT: {{^}}### In C++
// CXX-SHORT-NOT: more parts
// CXX-ALL: {{^}}## raw-owner
// CXX-ALL: {{^}}### A handle of C

// NONE: weavec: explain: 'escape' has parts 1 to {{[0-9]+}}, and no 99
// UNKNOWN: weavec: explain: no rule or report 'borrow'; 'weavec explain' lists the rules
// REPORT: {{^}}### `bad-cast`
// REPORT: weavec: bad-cast at
// REPORT-NOT: {{^}}###
