// RFC 0057 §7: the ledger (version 17) lists, for each unit, the contracts
// its calls use (`foreign`: declared ones with the row they lower to, and
// the library table's), the functions its safe code calls with no contract
// (`expects`, which the link must find compiled by WeaveC) and the ones its
// other code calls (`unchecked`), each with the contract the compiler
// proposes. The audit (version 12) says first whether the program is
// closed: every call that leaves the code WeaveC compiled has a contract.
// A function another unit of the ledgers defines is not foreign.
// RUN: rm -rf %t && mkdir -p %t/open %t/closed %t/mixed && cp %S/Inputs/foreign/* %t/
// RUN: cd %t && %weavec_cc -O1 -fweavec-safe -fweavec-summary -fweavec-ledger=open/ -c main.c -o open.o 2>&1 | FileCheck %s --check-prefix=SUMMARY
// RUN: cd %t && %weavec_cc -O1 -fweavec-ledger=open/ -c helper.c -o open-helper.o
// SUMMARY: weavec: main.c: {{.*}}1 of 1 functions safe; {{.*}}; 2 calls the link must find
//
// RUN: FileCheck %s --check-prefix=LEDGER --input-file=%t/open/open.o.ledger.json
// LEDGER: "expects": [
// LEDGER: "caller": "main"
// LEDGER: "column": 24
// LEDGER: "file": "main.c"
// LEDGER: "function": "lib_fill"
// LEDGER: "line": 10
// LEDGER: "places": 1
// LEDGER: "proposal": "WEAVEC_FOREIGN int lib_fill(char *WEAVEC_COUNTED_BY(n) out, int n);"
// LEDGER: "use": "call"
// LEDGER: "function": "lib_sum"
// LEDGER: "foreign": [
// LEDGER: "contract": "table"
// LEDGER: "function": "printf"
// LEDGER: "safeCalls": 1
// LEDGER: "unchecked": []
// LEDGER: "version": 18
//
// RUN: cd %t && %weavec_cc --weavec-audit open/ | FileCheck %s --check-prefix=OPEN
// OPEN: not closed: 2 functions safe code uses with no contract, which no unit of these ledgers defines (the link reports each as foreign-call unless a library weavec-cc compiled defines it) (0 declared, 1 of the table)
// OPEN-NEXT: 1 of 2 functions safe
// OPEN: contracts (what the program promises of code WeaveC did not compile):
// OPEN-NEXT: rows of the library table: 1 ({{.*}} 1)
// OPEN: what safe code uses with no contract (the link must find a definition WeaveC compiled):
// OPEN-NEXT: main.c:10:24: lib_fill (1 place, first in main): 'WEAVEC_FOREIGN int lib_fill(char *WEAVEC_COUNTED_BY(n) out, int n);'
// OPEN-NEXT: main.c:10:43: lib_sum (1 place, first in main): 'WEAVEC_FOREIGN int lib_sum(const int *WEAVEC_COUNTED_BY(count) values, int count);'
//
// With the contracts: closed, each contract with the row it lowers to and
// the calls that use it.
// RUN: cd %t && %weavec_cc -O1 -fweavec-safe -DCONTRACTS -fweavec-ledger=closed/ -c main.c -o closed.o
// RUN: cd %t && %weavec_cc -O1 -fweavec-ledger=closed/ -c helper.c -o closed-helper.o
// RUN: FileCheck %s --check-prefix=DECLARED --input-file=%t/closed/closed.o.ledger.json
// DECLARED: "expects": []
// DECLARED: "contract": "declared"
// DECLARED: "function": "lib_fill"
// DECLARED: "row": "lib_fill (rw:bytes(a1):null-if-zero(a1), int) -> int;"
// DECLARED: "row": "lib_sum (r:bytes(a1*4):null-if-zero(a1*4), int) -> int;"
// RUN: cd %t && %weavec_cc --weavec-audit closed/ | FileCheck %s --check-prefix=CLOSED
// CLOSED: closed: every call that leaves the code WeaveC compiled has a contract (2 declared, 1 of the table)
// CLOSED: contracts (what the program promises of code WeaveC did not compile):
// CLOSED-NEXT: contracts.h:2:20: lib_fill (rw:bytes(a1):null-if-zero(a1), int) -> int; 1 safe and 0 guarded calls
// CLOSED-NEXT: contracts.h:3:20: lib_sum (r:bytes(a1*4):null-if-zero(a1*4), int) -> int; 1 safe and 0 guarded calls
// CLOSED-NEXT: rows of the library table: 1 ({{.*}} 1)
// CLOSED: foreign calls with no contract (from code that is not safe; each with the contract proposed):
// CLOSED-EMPTY:
//
// The library's own ledger beside the first ones: its functions are
// defined by a unit of the ledgers, and the program is closed with no
// contract.
// RUN: cd %t && %weavec_cc -O1 -fweavec-ledger=open/ -c lib.c -o open-lib.o
// RUN: cd %t && %weavec_cc --weavec-audit open/ | FileCheck %s --check-prefix=DEFINED
// DEFINED: closed: every call that leaves the code WeaveC compiled has a contract (0 declared, 1 of the table)
// DEFINED: lib.c:2: lib_fill (guarded)
//
// A global is found the same way: the unit that defines it lists it
// (`defines`), and the audit resolves the use against the list.
// RUN: mkdir -p %t/names && cd %t && %weavec_cc -O1 -fweavec-safe -fweavec-ledger=names/ -c uses-names.c -o uses-names.o
// RUN: cd %t && %weavec_cc --weavec-audit names/ | FileCheck %s --check-prefix=NAMES-OPEN
// NAMES-OPEN: not closed: 1 function safe code uses with no contract, which no unit of these ledgers defines
// NAMES-OPEN: uses-names.c:2:34: lib_names (1 place, first in first): 'WEAVEC_FOREIGN extern const char *const lib_names[2];'
// RUN: cd %t && %weavec_cc -O1 -fweavec-ledger=names/ -c names.c -o names.o
// RUN: FileCheck %s --check-prefix=NAMES-LEDGER --input-file=%t/names/names.o.ledger.json
// NAMES-LEDGER: "defines": [
// NAMES-LEDGER-NEXT: "lib_names"
// RUN: cd %t && %weavec_cc --weavec-audit names/ | FileCheck %s --check-prefix=NAMES
// NAMES: closed: every call that leaves the code WeaveC compiled has a contract (0 declared, 0 of the table)
//
// A guarded function that calls with no contract compiles and links; the
// audit lists the call, and the program is not closed.
// RUN: cd %t && %weavec_cc -O1 -fweavec-safe -DCONTRACTS -fweavec-ledger=mixed/ -c main.c -o mixed.o
// RUN: cd %t && %weavec_cc -O1 -fweavec-ledger=mixed/ -c through.c -o through.o
// RUN: cd %t && %weavec_cc --weavec-audit mixed/ | FileCheck %s --check-prefix=MIXED
// MIXED: not closed: 1 foreign function called from code that is not safe with no contract (2 declared, 1 of the table)
// MIXED: foreign calls with no contract (from code that is not safe; each with the contract proposed):
// MIXED-NEXT: through.c:2:33: lib_fill (1 place, first in through): 'WEAVEC_FOREIGN int lib_fill(char *WEAVEC_COUNTED_BY(n) out, int n);'
//
// RUN: cd %t && %weavec_cc --weavec-audit --format=json mixed/ | FileCheck %s --check-prefix=JSON
// JSON: "foreign": {
// JSON: "closed": false
// JSON: "contracts": [
// JSON: "contract": "declared"
// JSON: "function": "lib_fill"
// JSON: "declared": 2
// JSON: "expects": []
// JSON: "table": 1
// JSON: "unchecked": [
// JSON: "caller": "through"
// JSON: "proposal": "WEAVEC_FOREIGN int lib_fill(char *WEAVEC_COUNTED_BY(n) out, int n);"
// JSON: "schema": "weavec-audit"
// JSON: "version": 13
