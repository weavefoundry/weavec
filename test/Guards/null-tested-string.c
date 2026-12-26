// RFC 0041 amendment 32: a string parameter that the function tests for null
// may be null, whatever another file gives it; one that it does not test may
// not, and the report names the parameter's declaration's other form.
// RUN: rm -rf %t && mkdir -p %t
// RUN: %weavec_cc -O2 -fweavec-safe -c %s -o %t/callee.o
// RUN: %weavec_cc -O2 -fweavec-safe -DCALLER -c %s -o %t/caller.o
// RUN: %weavec_cc %t/caller.o %t/callee.o -o %t/program
// RUN: %t/program | FileCheck %s
// RUN: not --crash %t/program again 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: %weavec_cc -O0 -fweavec-safe -c %s -o %t/callee0.o
// RUN: %weavec_cc %t/caller.o %t/callee0.o -o %t/program0
// RUN: %t/program0 | FileCheck %s
// CHECK: 0 0 0 0
// STOP: weavec: null-dereference
#include <stdio.h>
#include <weavec.h>

struct options {
  const char *WEAVEC_NULL_TERMINATED path;
};
int with_if(const char *WEAVEC_NULL_TERMINATED path);
int with_not(const char *WEAVEC_NULL_TERMINATED path);
int with_compare(const char *WEAVEC_NULL_TERMINATED path);
int with_and(const char *WEAVEC_NULL_TERMINATED path);
int untested(const char *WEAVEC_NULL_TERMINATED path);

#ifdef CALLER
int main(int argc, char **argv) {
  struct options options = {0};
  if (argc > 5)
    options.path = argv[1];
  printf("%d %d %d %d\n", with_if(options.path), with_not(options.path),
         with_compare(options.path), with_and(options.path));
  if (argc > 1)
    return untested(options.path);
  return 0;
}
#else
int with_if(const char *path) {
  if (path)
    return path[0] != 0;
  return 0;
}
int with_not(const char *path) {
  if (!path)
    return 0;
  return path[0] != 0;
}
int with_compare(const char *path) {
  return path == NULL ? 0 : path[0] != 0;
}
int with_and(const char *path) { return path && path[0] != 0; }
int untested(const char *path) { return path[0] != 0; }
#endif
