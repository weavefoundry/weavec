// RFC 0049 amendment, (D5) in C: a borrowed parameter stored in a field of a
// local struct does not outlive the call: the fix is the field's
// WEAVEC_BORROWED, and WEAVEC_ESCAPES on the parameter where the struct is not
// a local, or, less sure, where a call keeps it beside a local.
// RUN: not %weavec_cc -fsyntax-only -fweavec-safe -w -fdiagnostics-parseable-fixits %s 2>&1 | FileCheck %s
#include <weavec.h>

struct slice {
  const char *text;
  int length;
};
struct slice whole(const char *WEAVEC_NULL_TERMINATED text WEAVEC_LIFETIMEBOUND) {
  return (struct slice){text, 1};
}
// CHECK: fix-views.c:13:25: error: 'text' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]
// CHECK: fix-views.c:9:15: note: fix (likely): declare the member 'const char *WEAVEC_BORROWED text', which borrows
// CHECK-NOT: WEAVEC_ESCAPES
// CHECK: fix-it:"{{.*}}fix-views.c":{9:15-9:15}:"WEAVEC_BORROWED "

struct list {
  const char *last;
};
void push(struct list *l, const char *WEAVEC_ESCAPES text) { l->last = text; }
int count(const char *text) {
  struct list all = {0};
  push(&all, text);
  return 1;
}
// CHECK: error: 'text' is borrowed for this call and cannot be passed to the escaping parameter 'text' [weavec-safe:escape]
// CHECK: note: fix (likely): declare it 'const char *WEAVEC_ESCAPES text'; it may only be kept in 'all', a local

void keep(struct slice *s, const char *text) { s->text = text; }
// CHECK: error: 'text' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]
// CHECK: note: fix (certain): declare it 'const char *WEAVEC_ESCAPES text'
