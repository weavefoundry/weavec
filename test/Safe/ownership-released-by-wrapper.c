// RFC 0043 amendment 304: a function that takes a void pointer does not reach
// the members that were moved out of the block.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
void xfree(void *WEAVEC_OWNED p);
struct box;
void keep(struct box *WEAVEC_OWNED b);
struct pair {
  char *WEAVEC_OWNED a;
  char *WEAVEC_OWNED b;
};
struct box {
  int n;
  char *WEAVEC_OWNED text;
  struct pair two;
  struct box *WEAVEC_OWNED next;
};
void box_free(struct box *WEAVEC_OWNED b) {
  xfree(b->text);
  xfree(b->two.a);
  xfree(b->two.b);
  xfree(b->next);
  xfree(b);
}
void box_keep(struct box *WEAVEC_OWNED b) {
  xfree(b->text);
// expected-error@+1 {{'b' is moved to 'keep' while 'b->text' was moved out of it and not assigned [weavec-safe:owner-moved]}}
  keep(b);
}
void box_leak(struct box *WEAVEC_OWNED b) {
  xfree(b->text);
  xfree(b->two.a);
  xfree(b->two.b);
  xfree(b);
}
void box_half(struct box *WEAVEC_OWNED b, int k) {
  if (k)
    xfree(b->text);
  xfree(b->two.a);
  xfree(b->two.b);
  xfree(b->next);
  xfree(b);
}
struct holder {
  struct box *WEAVEC_OWNED top;
};
void hold_free(struct holder *h) {
  xfree(h->top->text);
  xfree(h->top->two.a);
  xfree(h->top->two.b);
  xfree(h->top->next);
  xfree(h->top);
  h->top = NULL;
}
