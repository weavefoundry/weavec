// RFC 0057 §4: a link is closed. Each safe unit records the functions it
// calls with no contract, and the driver looks, before the linker runs, for
// code WeaveC compiled that defines each: an object, an archive's member
// (named or found by -l in the command line's own -L directories), a shared
// library weavec-cc linked (it carries a mark), a partial link of such
// objects. A function nothing of the kind defines is `foreign-call`, with
// the call, the contract the compiler proposes from the call's own
// arguments, and the two other ways out. The contracts' header, the
// library compiled by weavec-cc, and a guarded shared library each close
// the link; a function through which no pointer crosses needs nothing; and
// -fweavec-summary counts what the link rests on.
// RUN: rm -rf %t && mkdir -p %t && cp %S/Inputs/foreign/* %t/
// RUN: cd %t && %weavec_cc -O1 -fno-weavec -c lib.c -o lib.o
// RUN: cd %t && %weavec_cc -O1 -c lib.c -o guarded.o
// RUN: cd %t && %weavec_cc -O1 -c helper.c -o helper.o
// RUN: cd %t && %weavec_cc -O1 -fno-weavec -c helper.c -o helper-foreign.o
// RUN: cd %t && %weavec_cc -O1 -fweavec-safe -c main.c -o main.o
// RUN: cd %t && %weavec_cc -O1 -fweavec-safe -DCONTRACTS -c main.c -o contracts.o
//
// No contract: the link stops, and no program is written.
// RUN: cd %t && not %weavec_cc main.o helper.o lib.o -o prog 2>&1 | FileCheck %s --check-prefix=OPEN
// (The error names the input that makes the call wherever it is in the link.)
// RUN: cd %t && not %weavec_cc helper.o lib.o main.o -o prog 2>&1 | FileCheck %s --check-prefix=OPEN
// RUN: cd %t && not ls prog
// OPEN: main.o: error: 'lib_fill' is called by safe code and no code WeaveC compiled defines it [weavec-safe:foreign-call]
// OPEN-NEXT: main.c:10:24: note: called here, in 'main'
// OPEN-NEXT: main.c:10:24: note: say what it does with what it is given: 'WEAVEC_FOREIGN int lib_fill(char *WEAVEC_COUNTED_BY(n) out, int n);'; or compile its library with weavec-cc; or call it from a function that is not safe
// OPEN-NEXT: note: 'weavec-cc --weavec-explain foreign-call' explains this rule
// OPEN-NEXT: main.o: error: 'lib_sum' is called by safe code and no code WeaveC compiled defines it [weavec-safe:foreign-call]
// OPEN-NEXT: main.c:10:43: note: called here, in 'main'
// OPEN-NEXT: main.c:10:43: note: say what it does with what it is given: 'WEAVEC_FOREIGN int lib_sum(const int *WEAVEC_COUNTED_BY(count) values, int count);'; or compile its library with weavec-cc; or call it from a function that is not safe
// OPEN-NOT: helper
//
// The same from an archive, named and through -l, and from a shared
// library weavec-cc did not make; -fno-weavec-definitions skips RFC 0051's
// comparison and not this one.
// RUN: cd %t && rm -f liblib.a && llvm-ar rc liblib.a lib.o 2>/dev/null || ar rc liblib.a lib.o
// RUN: cd %t && not %weavec_cc main.o helper.o liblib.a -o prog 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: cd %t && not %weavec_cc main.o helper.o -L. -llib -o prog 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: cd %t && %weavec_cc -fno-weavec %shared lib.c -o libplain%so
// RUN: cd %t && not %weavec_cc main.o helper.o libplain%so -o prog 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: cd %t && not %weavec_cc -fno-weavec-definitions main.o helper.o lib.o -o prog 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: cd %t && not ls prog
// STOP: main.o: error: 'lib_fill' is called by safe code and no code WeaveC compiled defines it [weavec-safe:foreign-call]
// STOP: main.o: error: 'lib_sum' is called by safe code and no code WeaveC compiled defines it [weavec-safe:foreign-call]
//
// The contracts close it: three functions by contract (the two and the
// library table's printf).
// RUN: cd %t && %weavec_cc -fweavec-summary contracts.o helper.o lib.o -o prog 2>&1 | FileCheck %s --check-prefix=CONTRACTS
// RUN: %t/prog | FileCheck %s --check-prefix=OUT
// CONTRACTS: weavec: prog: 3 objects, 1 safe; {{[0-9]+}} types, {{[0-9]+}} functions and {{[0-9]+}} globals agree; 3 foreign functions by contract, 0 with nothing crossing; closed
// OUT: 8 6 5
//
// -fweavec-contracts gives every unit the header.
// RUN: cd %t && %weavec_cc -O1 -fweavec-safe -fweavec-contracts=contracts.h -c main.c -o flag.o
// RUN: cd %t && %weavec_cc -fweavec-summary flag.o helper.o lib.o -o prog 2>&1 | FileCheck %s --check-prefix=CONTRACTS
//
// The library compiled by weavec-cc, as an object, an archive's member and
// a shared library, needs no contract.
// RUN: cd %t && %weavec_cc -fweavec-summary main.o helper.o guarded.o -o prog 2>&1 | FileCheck %s --check-prefix=COMPILED
// RUN: cd %t && rm -f libguarded.a && llvm-ar rc libguarded.a guarded.o 2>/dev/null || ar rc libguarded.a guarded.o
// RUN: cd %t && %weavec_cc -fweavec-summary main.o helper.o -L. -lguarded -o prog 2>&1 | FileCheck %s --check-prefix=COMPILED
// RUN: cd %t && %weavec_cc %shared lib.c -o libmarked%so
// RUN: cd %t && %weavec_cc -fweavec-summary main.o helper.o libmarked%so -Wl,-rpath,%t -o prog 2>&1 | FileCheck %s --check-prefix=COMPILED
// RUN: %t/prog | FileCheck %s --check-prefix=OUT
// COMPILED: weavec: prog: 3 objects, 1 safe; {{[0-9]+}} types, {{[0-9]+}} functions and {{[0-9]+}} globals agree; 1 foreign function by contract, 0 with nothing crossing; closed
//
// `helper` takes an int and returns one: nothing crosses, and code WeaveC
// did not compile may define it.
// RUN: cd %t && %weavec_cc -fweavec-summary contracts.o helper-foreign.o lib.o -o prog 2>&1 | FileCheck %s --check-prefix=NOTHING
// NOTHING: 3 foreign functions by contract, 1 with nothing crossing; closed
//
// An LTO object's record is its bitcode's.
// RUN: cd %t && %weavec_cc -O1 -flto -fweavec-safe -c main.c -o lto.o
// RUN: cd %t && not %weavec_cc -flto lto.o helper.o lib.o -o prog 2>&1 | FileCheck %s --check-prefix=LTO
// LTO: lto.o: error: 'lib_fill' is called by safe code and no code WeaveC compiled defines it [weavec-safe:foreign-call]
//
// A partial link carries its objects' records; one that joins an object
// WeaveC did not compile defines nothing a safe caller may rely on.
// RUN: cd %t && %weavec_cc -r main.o helper.o -o part.o 2>/dev/null
// RUN: cd %t && not %weavec_cc part.o lib.o -o prog 2>&1 | FileCheck %s --check-prefix=PARTIAL
// RUN: cd %t && %weavec_cc part.o guarded.o -o prog && %t/prog | FileCheck %s --check-prefix=OUT
// RUN: cd %t && %weavec_cc -r main.o helper.o lib.o -o mixed.o 2>/dev/null
// RUN: cd %t && not %weavec_cc mixed.o -o prog 2>&1 | FileCheck %s --check-prefix=MIXED
// PARTIAL: part.o: error: 'lib_fill' is called by safe code and no code WeaveC compiled defines it [weavec-safe:foreign-call]
// MIXED: mixed.o: error: 'lib_fill' is called by safe code and no code WeaveC compiled defines it [weavec-safe:foreign-call]
