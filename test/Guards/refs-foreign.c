// RFC 0058 §3.3, §5: a pointer handed to code WeaveC did not compile, for a
// parameter its contract says the callee keeps (`WEAVEC_ESCAPES`, a row's
// `kept`), marks the block it points into at the call, since no store the
// compiler sees puts it in memory; a parameter the callee only reads does
// not.
// RUN: %weavec_cc -O2 -fweavec-safe -S -emit-llvm %s -o - | FileCheck %s
#include <stdlib.h>
#include <weavec.h>

struct session {
  long balance;
};

WEAVEC_FOREIGN void lib_listen(void (*callback)(void *user), void *WEAVEC_ESCAPES user);
WEAVEC_FOREIGN long lib_peek(const struct session *session);

WEAVEC_SAFE void seen(void *user) { (void)user; }

// CHECK-LABEL: define {{.*}} @listen.weavec.safe(
// CHECK: store i8 1, ptr
// CHECK: call void @lib_listen(
__attribute__((noinline)) void listen(struct session *WEAVEC_ESCAPES session) {
  lib_listen(seen, session);
}

// CHECK-LABEL: define {{.*}} @peek.weavec.safe(
// CHECK-NOT: store i8 1,
// CHECK: call i64 @lib_peek(
__attribute__((noinline)) long peek(const struct session *session) {
  return lib_peek(session);
}
