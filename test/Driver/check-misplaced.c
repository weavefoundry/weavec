// RFC 0059 amendment 15: an annotation at the wrong side of its name says
// where it goes, and one used without weavec.h that the header is missing.
// RUN: not %weavec check %s -- -std=gnu17 2>&1 | FileCheck %s
// RUN: not %weavec check %s -- -std=gnu17 -DNONE 2>&1 | FileCheck %s --check-prefix=NONE
// RUN: not %weavec check --format=json %s -- -std=gnu17 | FileCheck %s --check-prefix=JSON
#ifndef NONE
#include <weavec.h>
#endif
struct json {
  int *WEAVEC_OWNED values;
  // NONE: check-misplaced.c:[[@LINE-1]]:8: error: 'WEAVEC_OWNED' needs '#include <weavec.h>' [weavec-safe:bad-annotation]
};
void clear(struct json *j WEAVEC_DROPS);
// CHECK: check-misplaced.c:[[@LINE-1]]:27: error: 'WEAVEC_DROPS' goes after the '*', before the name: '*WEAVEC_DROPS j' [weavec-safe:bad-annotation]
int sum(int *v WEAVEC_COUNTED_BY(n), int n);
// CHECK: check-misplaced.c:[[@LINE-1]]:16: error: 'WEAVEC_COUNTED_BY' goes after the '*', before the name: '*WEAVEC_COUNTED_BY(n) v'
const char *skip(const char *WEAVEC_NULL_TERMINATED WEAVEC_LIFETIMEBOUND s);
// CHECK: check-misplaced.c:[[@LINE-1]]:53: error: 'WEAVEC_LIFETIMEBOUND' goes after the name of the parameter that the result points into: 's WEAVEC_LIFETIMEBOUND'

// JSON: "remove":" WEAVEC_DROPS"
// JSON-SAME: "insert":"WEAVEC_DROPS "
// JSON: "insert":" WEAVEC_LIFETIMEBOUND"
