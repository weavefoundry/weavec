// RFC 0064 §2: a function that releases the block it is given, whose count it
// does not test, is for the last owner to call: the program stops with
// `owner-count` where the count says that there are others, in both builds.
// RUN: %weavec_cc -O2 -fweavec-safe -DOTHER -c %s -o %t.o
// RUN: %weavec_cc -O2 -fweavec-safe %s %t.o -o %t.fast
// RUN: %weavec_cc -O0 -fweavec-safe %s %t.o -o %t.full
// RUN: %t.fast | FileCheck %s --check-prefix=OK
// RUN: %t.full | FileCheck %s --check-prefix=OK
// RUN: not --crash %t.fast twice 2>&1 | FileCheck %s --check-prefix=TWICE
// RUN: not --crash %t.full twice 2>&1 | FileCheck %s --check-prefix=TWICE
// RUN: %weavec_cc -O2 -fweavec-safe -DOTHER -S -emit-llvm %s -o - | FileCheck %s --check-prefix=IR
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct head {
  short kind;
  unsigned short WEAVEC_REFCOUNT refs;
};
struct obj {
  long id;
  struct head h;
};
void obj_destroy(struct obj *WEAVEC_OWNED gone);

#ifdef OTHER
void obj_destroy(struct obj *WEAVEC_OWNED gone) {
  if (gone)
    printf("destroy %ld\n", gone->id);
  // TWICE: weavec: owner-count at {{.*}}owner-count.c:[[@LINE+1]]:{{[0-9]+}}: 'gone' is released while 'gone->h.refs' counts 2 owners
  free(gone);
}
// Where the count was tested, nothing is compared.
// IR-LABEL: define {{.*}}void @obj_unref
// IR-NOT: link_fail
// IR: {{^}}}
void obj_unref(struct obj *WEAVEC_OWNED o) {
  if (--o->h.refs == 0)
    free(o);
}
#else
static struct obj *WEAVEC_OWNED kept;

int main(int argc, char **argv) {
  (void)argv;
  obj_destroy(NULL);
  struct obj *o = calloc(1, sizeof *o);
  if (!o)
    return 1;
  o->id = 7;
  o->h.refs = 1;
  if (argc > 1) {
    o->h.refs++;
    kept = o;
  }
  obj_destroy(o);
  // OK: destroy 7
  // OK-NEXT: done
  puts("done");
  return 0;
}
#endif
