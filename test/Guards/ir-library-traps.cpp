// RFC 0039 §6: a failed check of the C++ library is a trap whose message is
// its debug location's. The optimizer may not make one trap of two (which
// has neither's location, so the program would stop without a report):
// each keeps its message, at every level.
// RUN: %weavec_cxx -O1 -S -emit-llvm %s -o - | FileCheck %s
// RUN: %weavec_cxx -O2 -fweavec-safe -S -emit-llvm %s -o - | FileCheck %s
// RUN: %weavec_cxx -O2 -g --target=aarch64-linux-gnu -fweavec-safe -S -emit-llvm %s -o - | FileCheck %s
// CHECK-DAG: @[[READ:[_a-zA-Z0-9.]+]] = private {{.*}}c"it is read\00"
// CHECK-DAG: @[[WRITTEN:[_a-zA-Z0-9.]+]] = private {{.*}}c"it is written\00"
[[noreturn]] inline void stop(int state) {
  if (state > 0)
    __builtin_verbose_trap("library", "it is read");
  __builtin_verbose_trap("library", "it is written");
}

struct Cell {
  int state = 0;
  int value = 0;
  void write(int next) {
    if (state != 0)
      stop(state);
    value = next;
  }
};

// CHECK-LABEL: define {{.*}}@{{.*}}twice
// CHECK: call void @__weavec_rt_library_assertion(ptr @[[READ]],
// CHECK-NEXT: call void @llvm.trap
// CHECK: call void @__weavec_rt_library_assertion(ptr @[[WRITTEN]],
// CHECK-NEXT: call void @llvm.trap
void twice(Cell &cell, int next) { cell.write(next); }
