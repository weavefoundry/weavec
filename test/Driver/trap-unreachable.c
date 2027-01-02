// RFC 0051, amendment 31: where nothing goes on, a guarded unit has a trap,
// and never the code of the next function.
// RUN: %weavec_cc -O0 -S %s -o - | FileCheck %s
// RUN: %weavec_cc -O2 -fweavec-safe-checks=full -S %s -o - | FileCheck %s
void other(int which);
int only(int which) {
  if (which == 1)
    return 7;
  other(which);
  __builtin_unreachable();
}
__attribute__((noinline)) int next(void) { return 8; }
// CHECK-LABEL: only:
// CHECK: {{ud2|brk}}
// CHECK-LABEL: next:
