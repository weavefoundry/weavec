// RFC 0043 amendment 216: a function that other files call, and that keeps what
// one parameter owns in what another points to, says WEAVEC_KEPT_BY.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stddef.h>
#include <weavec.h>
#include "Inputs/ownership-fills-another.h"
void text_drop(struct text *WEAVEC_DROPS t);
// expected-error@+1 {{what 'o' points to keeps a pointer into what 't' owns, which the declaration of 'e1' does not show [weavec-safe:escape]}}
void e1(struct text *t, struct slice *o) { o->at = t->at; o->length = t->length; }
// expected-error@+1 {{what is returned points into what 't' owns, which the declaration of 'e2' does not show [weavec-safe:escape]}}
struct slice e2(struct text *t) { return (struct slice){.at = t->at, .length = t->length}; }
struct slice e3(struct text *t WEAVEC_LIFETIMEBOUND) { return (struct slice){.at = t->at, .length = t->length}; }
void e4(struct text *WEAVEC_KEPT_BY(o) t, struct slice *o) { o->at = t->at; o->length = t->length; }
// expected-error@+1 {{what is returned points into what 't' owns, which the declaration of 'e5' does not show [weavec-safe:escape]}}
const char *e5(struct text *t, const char *u WEAVEC_LIFETIMEBOUND, int n) { return n ? t->at : u; }
void e6(struct doc *d) { d->all.at = d->t.at; d->all.length = d->t.length; }
