// RFC 0049 amendment 22: a function whose returns are all a part of one
// parameter, a literal or null returns a borrow of that parameter.
// RUN: not %weavec_cc -fweavec-safe -fsyntax-only %s 2>&1 | FileCheck %s
// (They are declared in a header: of one that is not, the compiler finds it,
// RFC 0041 amendment 24.)
#include "Inputs/lifetime.h"
#include <string.h>
#include <weavec.h>

const char *extension(const char *path) {
  const char *dot = strrchr(path, '.');
  return dot ? dot + 1 : "";
}
// CHECK: fix (likely): declare it 'const char *path WEAVEC_LIFETIMEBOUND', and at {{.*}}; every return of 'extension' gives 'path'

const char *base(const char *name) {
  const char *slash = strrchr(name, '/');
  if (slash == NULL)
    return name;
  slash++;
  return *slash ? slash : NULL;
}
// CHECK: declare it 'const char *name WEAVEC_LIFETIMEBOUND', and at {{.*}}; every return of 'base' gives 'name'

// Of two parameters, neither is every return's.
const char *longer(const char *left, const char *right) {
  return strlen(left) < strlen(right) ? right : left;
}
// CHECK-NOT: every return of 'longer'
