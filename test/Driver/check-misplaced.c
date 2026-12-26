// RFC 0059 amendment 15: an annotation at the wrong side of its name says
// where it goes, and one used without weavec.h says what is missing.
// RUN: not %weavec check %s -- -std=gnu17 2>&1 | FileCheck %s
// RUN: not %weavec check %s -- -std=gnu17 -DNONE 2>&1 | FileCheck %s --check-prefix=NONE
// RUN: not %weavec check --format=json %s -- -std=gnu17 | FileCheck %s --check-prefix=JSON
#ifndef NONE
#include <weavec.h>
#endif
struct json {
  int *WEAVEC_OWNED values;
};
void clear(struct json *j WEAVEC_DROPS);
// NONE: check-misplaced.c:[[@LINE-1]]:{{[0-9]+}}: error: expected
// NONE: note: the WEAVEC_ annotations are in <weavec.h>: add '#include <weavec.h>'
// CHECK: check-misplaced.c:[[@LINE-3]]:27: error: WEAVEC_DROPS is a part of the pointer's type: it goes after the '*', before the name
// CHECK: note: write '*WEAVEC_DROPS j'
int sum(int *v WEAVEC_COUNTED_BY(n), int n);
// CHECK: check-misplaced.c:[[@LINE-1]]:16: error: WEAVEC_COUNTED_BY is a part
// CHECK: note: write '*WEAVEC_COUNTED_BY(n) v'
const char *skip(const char *WEAVEC_NULL_TERMINATED WEAVEC_LIFETIMEBOUND s);
// CHECK: check-misplaced.c:[[@LINE-1]]:53: error: WEAVEC_LIFETIMEBOUND is for the parameter: it goes after its name
// CHECK: note: write 's WEAVEC_LIFETIMEBOUND'

// JSON: "remove":" WEAVEC_DROPS"
// JSON-SAME: "insert":"WEAVEC_DROPS "
// JSON: "insert":" WEAVEC_LIFETIMEBOUND"
