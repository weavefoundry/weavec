// RFC 0057 §5, §6: what a call through a contract compiles to. In a fast
// safe unit the caller holds the argument's bound, so the contract's count
// is compared with it before a direct call, with nothing after it; a local
// lent to the call stays in a plain frame (the contract says the library
// keeps no pointer to it). A checked unit also watches what the library writes
// (`__weavec_rt_foreign_before`, `__weavec_rt_foreign_after`), with both
// calls made only where the byte after the contract's bytes is in no whole
// granule of an object (a redzone, or an object's last granule). A guarded
// unit guards the range the contract states, as it does for a row of the
// library table. A contract function whose address is taken is called
// through a thunk that makes the same checks, named with a hash of the
// contract so that two units that declare it alike share one.
// RUN: %weavec_cc -O2 -fweavec-safe -S -emit-llvm %s -o - | FileCheck %s --check-prefix=FAST
// RUN: %weavec_cc -O2 -fweavec-safe -fweavec-safe-checks=full -S -emit-llvm %s -o - | FileCheck %s --check-prefix=FULL
// RUN: %weavec_cc -O2 -S -emit-llvm %s -o - | FileCheck %s --check-prefix=GUARDED
#include <stddef.h>
#include <weavec.h>

struct lib_ctx;
WEAVEC_FOREIGN int lib_write(struct lib_ctx *ctx, char *WEAVEC_COUNTED_BY(n) out, size_t n);
typedef int (*writer)(struct lib_ctx *, char *WEAVEC_COUNTED_BY(n), size_t n);

// FAST-LABEL: define {{.*}}i32 @fills.weavec.safe(ptr {{.*}}%ctx, ptr {{.*}}%out, i64 {{.*}}%n, i64 {{.*}}%m)
// FAST-NOT: __weavec_rt_guard
// FAST: icmp ugt i64 %{{.*}}, %m
// FAST: call preserve_allcc void @__weavec_rt_bounds_fail(
// FAST-NEXT: unreachable
// FAST-NOT: __weavec_rt_foreign
// FAST: call i32 @lib_write(ptr {{.*}}%ctx, ptr {{.*}}%out, i64 {{.*}}%m)
// FAST-NOT: __weavec_rt_foreign
// FAST: ret i32

// FULL-LABEL: define {{.*}}i32 @fills.weavec.safe(
// FULL: call preserve_allcc void @__weavec_rt_bounds_fail(
// FULL: [[GRANULE:%.*]] = load i8, ptr
// FULL-NEXT: [[REDZONE:%.*]] = icmp ugt i8 [[GRANULE]], 127
// FULL-NEXT: br i1 [[REDZONE]],
// FULL: [[ANSWER:%.*]] = {{.*}}call i32 @__weavec_rt_foreign_before(ptr %out, i64 %m, ptr {{.*}}@__weavec.site{{.*}}, ptr {{.*}}@__weavec.file{{.*}}, i32 2)
// FULL: [[WATCHED:%.*]] = phi i32 [ [[ANSWER]], %{{.*}} ], [ 0, %{{.*}} ]
// FULL-NEXT: call i32 @lib_write(ptr {{.*}}%ctx, ptr {{.*}}%out, i64 {{.*}}%m)
// FULL-NEXT: icmp ne i32 [[WATCHED]], 0
// FULL: call void @__weavec_rt_foreign_after(ptr %out, i32 2, i32 [[WATCHED]])

// GUARDED-LABEL: define {{.*}}i32 @fills(ptr {{.*}}%ctx, ptr {{.*}}%out, i64 {{.*}}%n, i64 {{.*}}%m)
// GUARDED: call preserve_allcc void @__weavec_rt_guard(i64 %{{.*}}, i64 %m, ptr @__weavec.site
// GUARDED-NOT: __weavec_rt_foreign
// GUARDED: call i32 @lib_write(ptr {{.*}}%ctx, ptr {{.*}}%out, i64 {{.*}}%m)
int fills(struct lib_ctx *ctx, char *WEAVEC_COUNTED_BY(n) out, size_t n, size_t m) {
  return lib_write(ctx, out, m);
}

// A lent local: a plain frame and no record of it in a fast unit.
// FAST-LABEL: define {{.*}}i32 @local.weavec.safe(
// FAST-NEXT: entry:
// FAST-NEXT: %buffer = alloca [32 x i8], align {{[0-9]+}}
// FAST-NOT: weavec.frame
// FAST-NOT: __weavec_rt_frame
// FAST-NOT: __weavec_rt_guard
// FAST: call i32 @lib_write(ptr {{.*}}%ctx, ptr {{.*}}%buffer, i64 noundef 32)
// FAST: ret i32

// FULL-LABEL: define {{.*}}i32 @local.weavec.safe(
// FULL: %weavec.frame = alloca [128 x i8], align 32
// FULL: [[ANSWER:%.*]] = {{.*}}call i32 @__weavec_rt_foreign_before(ptr {{.*}}%buffer, i64 32, ptr
// FULL: [[WATCHED:%.*]] = phi i32 [ [[ANSWER]], %{{.*}} ], [ 0, %{{.*}} ]
// FULL-NEXT: call i32 @lib_write(
// FULL: call void @__weavec_rt_foreign_after(ptr {{.*}}%buffer, i32 2, i32 [[WATCHED]])

// GUARDED-LABEL: define {{.*}}i32 @local(
// GUARDED: %weavec.frame = alloca [128 x i8], align 32
// GUARDED: call i32 @lib_write(
int local(struct lib_ctx *ctx) {
  char buffer[32];
  return lib_write(ctx, buffer, sizeof(buffer)) + buffer[0];
}

// What the program's contract says is only read is watched too in a
// checked unit (its `const` may be wrong), and not in a fast one.
WEAVEC_FOREIGN int lib_sum(const char *WEAVEC_COUNTED_BY(n) in, size_t n);
// FAST-LABEL: define {{.*}}i32 @sums.weavec.safe(
// FAST-NOT: __weavec_rt_foreign
// FAST: call i32 @lib_sum(
// FULL-LABEL: define {{.*}}i32 @sums.weavec.safe(
// FULL: [[ANSWER:%.*]] = {{.*}}call i32 @__weavec_rt_foreign_before(ptr %in, i64 %m, ptr {{.*}}, ptr {{.*}}, i32 1)
// FULL: call i32 @lib_sum(ptr {{.*}}%in, i64 {{.*}}%m)
// FULL: call void @__weavec_rt_foreign_after(ptr %in, i32 1, i32
int sums(const char *WEAVEC_COUNTED_BY(n) in, size_t n, size_t m) { return lib_sum(in, m); }

// A bound that is an end gives the bytes from the pointer to it, and an
// end before the pointer more than any bound has.
WEAVEC_FOREIGN int lib_span(char *WEAVEC_ENDED_BY(end) begin, char *end);
// FAST-LABEL: define {{.*}}i32 @spans.weavec.safe(ptr {{.*}}%out, i64 {{.*}}%n, ptr {{.*}}%end
// FAST: [[BEFORE:%.*]] = icmp ult ptr %end, %out
// FAST: [[BYTES:%.*]] = sub i64 %{{.*}}, %{{.*}}
// FAST: [[SPAN:%.*]] = select i1 [[BEFORE]], i64 -1, i64 [[BYTES]]
// FAST: icmp ugt i64 %{{.*}}, [[SPAN]]
// FAST: call preserve_allcc void @__weavec_rt_bounds_fail(
// FAST: call i32 @lib_span(ptr {{.*}}%out, ptr {{.*}}%end)
// GUARDED-LABEL: define {{.*}}i32 @spans(ptr {{.*}}%out, i64 {{.*}}%n, ptr {{.*}}%end)
// GUARDED: [[BEFORE:%.*]] = icmp ult ptr %end, %out
// GUARDED: [[SPAN:%.*]] = select i1 [[BEFORE]], i64 -1, i64 %{{.*}}
// GUARDED: call void @__weavec_rt_range(i64 %{{.*}}, i64 [[SPAN]], ptr @__weavec.site
// GUARDED: call i32 @lib_span(ptr {{.*}}%out, ptr {{.*}}%end)
int spans(char *WEAVEC_COUNTED_BY(n) out, size_t n, char *end) { return lib_span(out, end); }

// FAST-LABEL: define {{.*}}ptr @address.weavec.safe()
// FAST: ret ptr @__weavec_thunk_lib_write.[[HASH:[0-9a-f]+]]
// FAST: define linkonce_odr i32 @__weavec_thunk_lib_write.[[HASH]](ptr noundef %0, ptr noundef %1, i64 noundef %2)
// FAST: call preserve_allcc void @__weavec_rt_guard(i64 %{{.*}}, i64 %2, ptr @__weavec.site
// FAST-NOT: __weavec_rt_foreign
// FAST: call i32 @lib_write(ptr %0, ptr %1, i64 %2)

// FULL: define linkonce_odr i32 @__weavec_thunk_lib_write.{{[0-9a-f]+}}(
// FULL: [[ANSWER:%.*]] = {{.*}}call i32 @__weavec_rt_foreign_before(ptr %1, i64 %2, ptr
// FULL: [[WATCHED:%.*]] = phi i32 [ [[ANSWER]], %{{.*}} ], [ 0, %{{.*}} ]
// FULL-NEXT: call i32 @lib_write(ptr %0, ptr %1, i64 %2)
// FULL: call void @__weavec_rt_foreign_after(ptr %1, i32 2, i32 [[WATCHED]])

// GUARDED-LABEL: define {{.*}}ptr @address()
// GUARDED: ret ptr @__weavec_thunk_lib_write.[[HASH:[0-9a-f]+]]
// GUARDED: define linkonce_odr i32 @__weavec_thunk_lib_write.[[HASH]](
// GUARDED: call preserve_allcc void @__weavec_rt_guard(i64 %{{.*}}, i64 %2, ptr @__weavec.site
// GUARDED: call i32 @lib_write(ptr %0, ptr %1, i64 %2)
writer address(void) { return lib_write; }
