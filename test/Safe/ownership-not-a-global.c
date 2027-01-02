// RFC 0043 amendment 307: an owner that compares equal to the address of a
// global has no block.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
struct buf {
  int n;
};
struct buf standard;
void done(struct buf *WEAVEC_OWNED b) {
  if (b != &standard)
    free(b);
}
void done2(struct buf *WEAVEC_OWNED b) {
  if (b == &standard)
    return;
  free(b);
}
void bad(struct buf *WEAVEC_OWNED b) {
  if (b == &standard)
    free(b);
// expected-error@+1 {{returning while 'b' may still own its block [weavec-safe:owner-leak]}}
}
void done3(struct buf *WEAVEC_OWNED b, int m) {
  if (b != &standard && m)
    free(b);
// expected-error@+1 {{returning while 'b' may still own its block [weavec-safe:owner-leak]}}
}
