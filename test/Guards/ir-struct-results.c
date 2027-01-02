// RFC 0041 amendment 20: a safe function's result is compared with its
// locals wherever the ABI returns the pointers a struct or a union holds: in
// pointer registers (x86-64), in integer registers (AArch64) or in memory.
// The checker says where they are. An integer result is only a number.
// RUN: %weavec_cc --target=x86_64-linux-gnu -O0 -fweavec-safe -S -emit-llvm %s -o - | FileCheck %s
// RUN: %weavec_cc --target=aarch64-linux-gnu -O0 -fweavec-safe -S -emit-llvm %s -o - | FileCheck %s --check-prefixes=CHECK,ARM
// RUN: %weavec_cc --target=arm64-apple-macos14 -O0 -fweavec-safe -S -emit-llvm %s -o - | FileCheck %s --check-prefixes=CHECK,ARM
// RUN: %weavec_cc --target=aarch64-linux-gnu -O2 -fweavec-safe -S -emit-llvm %s -o - | FileCheck %s
struct one { int *p; };
struct mixed { long n; int *p; };
struct inner { struct one o[2]; };
struct large { long pad[4]; struct one o; };
union word { long l; int *p; };
struct plain { long a, b; };

// CHECK-LABEL: @one(
// CHECK: call void @__weavec_rt_local_escape
struct one one(int x) { int v = x; struct one s; s.p = &v; return s; }
// CHECK-LABEL: @mixed(
// ARM: extractvalue [2 x i64] %{{.*}}, 1
// CHECK: call void @__weavec_rt_local_escape
struct mixed mixed(int x) { int v = x; struct mixed s = {0}; s.p = &v; return s; }
// CHECK-LABEL: @inner(
// CHECK: call void @__weavec_rt_local_escape
struct inner inner(int x) { int v = x; struct inner s = {0}; s.o[1].p = &v; return s; }
// CHECK-LABEL: @large(
// CHECK: call void @__weavec_rt_local_escape
struct large large(int x) { int v = x; struct large s = {0}; s.o.p = &v; return s; }
// CHECK-LABEL: @word(
// CHECK: call void @__weavec_rt_local_escape
union word word(int x) { int v = x; union word s; s.p = &v; return s; }
// CHECK-LABEL: @plain(
// CHECK-NOT: call void @__weavec_rt_local_escape
struct plain plain(int x) { int v = x; struct one s; s.p = &v; struct plain n = {(long)s.p, *s.p}; return n; }
// CHECK-LABEL: @number(
// CHECK-NOT: call void @__weavec_rt_local_escape
long number(int x) { int v = x; struct one s; s.p = &v; return (long)s.p; }
