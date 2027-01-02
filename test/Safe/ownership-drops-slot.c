// RFC 0043 amendment 186: `WEAVEC_DROPS` on a pointer to an owner: the function
// releases what is there and leaves null.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>

struct num {
  char *WEAVEC_OWNED digits;
  int refs;
};
struct rec {
  struct num *WEAVEC_OWNED n;
};

void num_drop(struct num *WEAVEC_OWNED *WEAVEC_DROPS n);

void rec_free(struct rec *WEAVEC_OWNED r) {
  num_drop(&r->n);
  free(r);
}

void drops(struct num *WEAVEC_OWNED *WEAVEC_DROPS n) {
  if (*n != NULL)
    free((*n)->digits);
  free(*n);
  *n = NULL;
}

void leaves(struct num *WEAVEC_OWNED *WEAVEC_DROPS n) {
  (*n)->refs = 0;
} // expected-error {{returning while '*n' may still own its block, and 'n' is WEAVEC_DROPS}}

int used_after(struct rec *r) {
  struct num *kept = r->n;
  num_drop(&r->n);
  return kept->refs; // expected-error {{'kept' points into what 'r->n' owned before it was replaced}}
}
