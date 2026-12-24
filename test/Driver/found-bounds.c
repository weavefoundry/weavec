// RFC 0056 §8: what a unit that finds bounds tells its author. The summary
// line counts the declarations whose bounds are found; -Rpass=weavec-safe
// names each arrival and the declaration that would compare with a count
// instead; the ledger (version 17) lists each declaration once, with the
// functions that need it and the fixes the planner proposes, and counts the
// questions placed in the code; the audit (version 12) prints the list,
// most needed first. `--weavec-fix-bounds` writes the certain declarations
// (none here), `=likely` the likely ones too, after which only the bound with no
// proposal is found;
// a dry run prints the diff and writes nothing. Under a survey the
// functions that are not safe are listed too. `-fweavec-safe-bounds=declared`
// finds nothing: the indexes are errors.
// RUN: rm -rf %t && mkdir -p %t && cp %S/Inputs/found-list.c %t/list.c
// RUN: cd %t && %weavec_cc -O2 -fweavec-safe -fweavec-summary -Rpass=weavec-safe -fweavec-ledger=%t/ledger/ -c list.c -o list.o 2>&1 | FileCheck %s --check-prefix=COMPILE
// RUN: FileCheck %s --check-prefix=LEDGER < %t/ledger/list.o.ledger.json
// RUN: %weavec_cc --weavec-audit %t/ledger | FileCheck %s --check-prefix=AUDIT
// RUN: %weavec_cc --weavec-audit --format=json %t/ledger | FileCheck %s --check-prefix=JSON
// RUN: not %weavec_cc --weavec-fix-bounds=some %t/ledger 2>&1 | FileCheck %s --check-prefix=BAD
// The fixer needs a survey's ledgers.
// RUN: cd %t && %weavec_cc -O2 -fweavec-safe -fweavec-safe-survey -fno-weavec-summary -fweavec-ledger=%t/survey/ -c list.c -o list.o
// RUN: cd %t && %weavec_cc --weavec-fix-bounds --dry-run %t/survey | count 0
// RUN: cd %t && %weavec_cc --weavec-fix-bounds=likely --dry-run %t/survey | FileCheck %s --check-prefix=DRY
// RUN: cmp %S/Inputs/found-list.c %t/list.c
// RUN: cd %t && %weavec_cc --weavec-fix-bounds %t/survey | FileCheck %s --check-prefix=CERTAIN
// RUN: cmp %S/Inputs/found-list.c %t/list.c
// RUN: cd %t && %weavec_cc --weavec-fix-bounds=likely %t/survey | FileCheck %s --check-prefix=LIKELY
// RUN: FileCheck %s --check-prefix=FIXED < %t/list.c
// What the fixer wrote compiles and runs.
// RUN: cd %t && %weavec_cc -O2 -fweavec-safe list.c -o %t/prog && %t/prog
// A survey of the unit compiled without -fweavec-safe lists the bounds of
// the functions that are not safe as well.
// RUN: cp %S/Inputs/found-list.c %t/list.c
// RUN: cd %t && %weavec_cc -O2 -fweavec-safe-survey -fno-weavec-summary -fweavec-ledger=%t/guarded/ -c list.c -o list.o
// RUN: %weavec_cc --weavec-audit %t/guarded | FileCheck %s --check-prefix=SURVEY
// RUN: cd %t && not %weavec_cc -O2 -fweavec-safe -fweavec-safe-bounds=declared -Rpass=weavec-safe -fsyntax-only list.c 2>&1 | FileCheck %s --check-prefix=DECLARED

// COMPILE: list.c:12:1: remark: the bound of 'values' is found when 'sum' runs; 'const int *WEAVEC_COUNTED_BY(n) values' compares with a count instead [-Rpass=weavec-safe]
// COMPILE: list.c:22:15: remark: the bound of 'b->data' is found when 'total' runs; 'int *WEAVEC_COUNTED_BY(count) data' compares with a count instead [-Rpass=weavec-safe]
// COMPILE: list.c:26:58: remark: the bound of 'b->data' is found when 'last' runs; 'int *WEAVEC_COUNTED_BY(count) data' compares with a count instead [-Rpass=weavec-safe]
// COMPILE: list.c:28:1: remark: the bound of 'p' is found when 'third' runs; 'const int *WEAVEC_COUNTED_BY(3) p' compares with a count instead [-Rpass=weavec-safe]
// COMPILE: list.c:30:1: remark: the bound of 'text' is found when 'length' runs; 'const char *WEAVEC_NULL_TERMINATED text' compares with a count instead [-Rpass=weavec-safe]
// COMPILE: list.c:32:1: remark: the bound of 'p' is found when 'peek' runs; a declared bound compares with a count instead [-Rpass=weavec-safe]
// COMPILE: weavec: list.c: {{.*}}; 7 of 7 functions safe; {{.*}}; 5 bounds found

// LEDGER: "found": [
// LEDGER: "declaration": "{{.*}}list.c|buffer::data",
// LEDGER: "functions": [
// LEDGER-NEXT: "total",
// LEDGER-NEXT: "last"
// LEDGER-NEXT: ],
// LEDGER-NEXT: "kind": "member",
// LEDGER-NEXT: "line": 8,
// LEDGER-NEXT: "name": "buffer::data",
// LEDGER: "places": 2,
// LEDGER-NEXT: "rules": [
// LEDGER-NEXT: "index-single"
// LEDGER: "kind": "parameter",
// LEDGER: "name": "text",
// LEDGER: "of": "length",
// LEDGER: "call-args"
// LEDGER: "summary": {
// LEDGER: "boundQuestions": {{[1-9][0-9]*}},
// LEDGER: "foundBounds": 5,
// LEDGER: "version": 18

// AUDIT: bounds found when safe functions run (a declared bound compares with a count instead; 'weavec-cc --weavec-fix-bounds <ledger>' writes the certain ones), most needed first:
// AUDIT-NEXT: {{.*}}list.c:8: member 'buffer::data', needed by 2 functions; likely: 'int *WEAVEC_COUNTED_BY(count) data'
// AUDIT-DAG: {{.*}}list.c:30: parameter 'text' of 'length', needed by 1 function; likely: 'const char *WEAVEC_NULL_TERMINATED text'
// AUDIT-DAG: {{.*}}list.c:12: parameter 'values' of 'sum', needed by 1 function; likely: 'const int *WEAVEC_COUNTED_BY(n) values'
// AUDIT-DAG: {{.*}}list.c:28: parameter 'p' of 'third', needed by 1 function; likely: 'const int *WEAVEC_COUNTED_BY(3) p'

// JSON: "found": [
// JSON: "declaration": "{{.*}}list.c|buffer::data",
// JSON: "level": "likely",
// JSON: "text": "int *WEAVEC_COUNTED_BY(count) data"
// JSON: "version": 13

// BAD: error: '--weavec-fix-bounds=some': expected '--weavec-fix-bounds', '--weavec-fix-bounds=certain' or '--weavec-fix-bounds=likely'

// DRY: +++ {{.*}}list.c
// DRY: +  int *WEAVEC_COUNTED_BY(count) data;
// DRY: +WEAVEC_SAFE int sum(const int *WEAVEC_COUNTED_BY(n) values, int n) {

// CERTAIN: weavec: fix: round 1: nothing to apply
// CERTAIN: weavec: fix: 0 edits in 0 files; 5 bounds found before, 5 after; 0 errors before, 0 after

// LIKELY: weavec: fix: round 1: 4 edits in 1 files (0 certain, 4 likely); 1 bounds found after
// LIKELY: weavec: fix: round 2: nothing to apply
// LIKELY: 5 bounds found before, 1 after; 0 errors before, 0 after

// FIXED: int *WEAVEC_COUNTED_BY(count) data;
// FIXED: WEAVEC_SAFE int sum(const int *WEAVEC_COUNTED_BY(n) values, int n) {
// FIXED: WEAVEC_SAFE int third(const int *WEAVEC_COUNTED_BY(3) p) { return p[2]; }
// FIXED: WEAVEC_SAFE size_t length(const char *WEAVEC_NULL_TERMINATED text) { return strlen(text); }

// SURVEY: bounds found when safe functions run
// SURVEY: {{.*}}list.c:32: parameter 'p' of 'peek', needed by 1 function

// DECLARED-NOT: is found when
// DECLARED: list.c:15:14: error: 'values' points to one object and cannot be indexed or offset [weavec-safe:index-single]
// DECLARED-NOT: is found when
