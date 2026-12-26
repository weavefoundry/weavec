// The audit's list of the allocations a fast unit could not type names
// allocations: a `free` allocates nothing, and its block goes back to its
// pool (RFC 0055 §3). A function's entry and its body are one function, and
// a file has the name the command gave it.
// RUN: rm -rf %t.dir && mkdir -p %t.dir && cp %s %t.dir/a.c && cd %t.dir
// RUN: %weavec_cc -O2 -fweavec-safe -fweavec-ledger=typed/ -c a.c
// RUN: %weavec audit typed/ | FileCheck %s --check-prefix=TYPED
// RUN: %weavec_cc -O2 -fweavec-safe -DUNTYPED -fweavec-ledger=untyped/ -c a.c
// RUN: %weavec audit untyped/ | FileCheck %s --check-prefix=UNTYPED
// TYPED: allocations fast units could not type (they wait for a sweep):
// TYPED-NOT: job_
// UNTYPED: allocations fast units could not type (they wait for a sweep):
// UNTYPED-NEXT: {{^}}  a.c:[[#@LINE+16]]: job_name (no typed form){{$}}
// UNTYPED-NOT: job_
#include <stdlib.h>
#include <stdio.h>
#include <weavec.h>

struct job {
  int id;
};

void job_free(struct job *WEAVEC_OWNED job) { free(job); }

struct job *WEAVEC_OWNED job_new(void) { return malloc(sizeof(struct job)); }

#ifdef UNTYPED
char *WEAVEC_OWNED job_name(const char *WEAVEC_NULL_TERMINATED name) {
  char *copy = aligned_alloc(16, 32);
  if (copy)
    snprintf(copy, 32, "%s", name);
  return copy;
}
#endif
