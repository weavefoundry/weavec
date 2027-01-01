// What a computed goto leaves: its locals end there (RFC 0043, amendment
// 311), though such a jump is no part of the safe language.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
struct v {
  int k;
};
int run(const unsigned char *WEAVEC_COUNTED_BY(n) code, int n) {
// expected-error@+4 {{a label's address cannot be in a safe function [weavec-safe:no-asm]}}
// expected-error@+3 {{a label's address cannot be in a safe function [weavec-safe:no-asm]}}
// expected-error@+2 {{a label's address cannot be in a safe function [weavec-safe:no-asm]}}
// expected-error@+1 {{a label's address cannot be in a safe function [weavec-safe:no-asm]}}
  static const void *const go[] = {&&add, &&make, &&drop, &&stop};
  int sum = 0;
  int i = 0;
  struct v *at = NULL;
  struct v keep = {0};
// expected-error@+1 {{a computed goto cannot be in a safe function [weavec-safe:no-asm]}}
  goto *go[code[i] & 3];
add:
  {
    int *s = &sum;
    *s += 1;
    i++;
// expected-error@+1 {{a computed goto cannot be in a safe function [weavec-safe:no-asm]}}
    goto *go[code[i] & 3];
  }
make:
  {
    struct v *WEAVEC_OWNED p = malloc(sizeof *p);
    if (!p)
      return -1;
    p->k = i++;
    sum += p->k;
// expected-error@+2 {{a computed goto cannot be in a safe function [weavec-safe:no-asm]}}
// expected-error@+1 {{'p' goes out of scope while it may still own its block [weavec-safe:owner-leak]}}
    goto *go[code[i] & 3];
  }
drop:
  {
    struct v here = {i++};
    struct v *q = malloc(sizeof *q);
    free(q);
    at = &here;
// expected-error@+1 {{a computed goto cannot be in a safe function [weavec-safe:no-asm]}}
    goto *go[code[i] & 3];
  }
stop:
// expected-error@+1 {{'at' points to 'here', which is gone: its scope has ended [weavec-safe:stale-borrow]}}
  return sum + (at ? at->k : keep.k);
}
