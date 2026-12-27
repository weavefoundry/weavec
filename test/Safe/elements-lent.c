// RFC 0042 amendment 36: the address of an element of an array of pointers in a
// struct is given to a function whose parameter says of the pointer what the
// elements do, as the address of a member is; also in a tagged union, whose
// member the program watches during the call (RFC 0054 amendment 35).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>

struct num {
  int refs;
};
struct node {
  int leaf;
  union {
    struct num *WEAVEC_OWNED num[64] WEAVEC_WHEN(1);
    struct node *WEAVEC_OWNED down[64] WEAVEC_WHEN(0);
  } u WEAVEC_TAGGED_BY(leaf);
};
struct plain {
  struct num *WEAVEC_OWNED num[64];
  struct num *seen[4];
};
void num_drop(struct num *WEAVEC_OWNED *WEAVEC_DROPS n);
void num_look(struct num **n);

void free_leaf(struct node *n) {
  if (n->leaf == 1)
    for (int i = 0; i < 64; i++)
      num_drop(&n->u.num[i]);
}
void free_plain(struct plain *p) {
  for (int i = 0; i < 64; i++)
    num_drop(&p->num[i]);
}
void look(struct plain *p) { num_look(&p->seen[1]); }

void not_the_same(struct plain *p) {
  num_look(&p->num[0]); // expected-error {{'&p->num[0]' points to owners and parameter 1 of 'num_look' does not say so}} expected-error {{the address of a pointer field cannot leave a safe function}}
}
