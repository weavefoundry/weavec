// RFC 0070 §1: the owner that a foreign maker returns borrows what its contract
// says WEAVEC_LIFETIMEBOUND of.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <weavec.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
struct reader;
struct holder { struct reader *WEAVEC_OWNED p; };
struct reader *WEAVEC_OWNED rd(const char *t WEAVEC_LIFETIMEBOUND) WEAVEC_FOREIGN;
int next(struct reader *r) WEAVEC_FOREIGN;
void rfree(struct reader *WEAVEC_OWNED r) WEAVEC_FOREIGN;
// expected-error@+1 {{'r' points into what 't' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
struct reader *WEAVEC_OWNED e5(void) { char *t = strdup("abc"); if (!t) return NULL; struct reader *r = rd(t); if (r) next(r); free(t); return r; }
// expected-error@+1 {{'r' points into what 't' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
void e6(void) { char *t = strdup("abc"); if (!t) return; struct reader *r = rd(t); free(t); rfree(r); }
void ok(void) { char *t = strdup("abc"); if (!t) return; struct reader *r = rd(t); if (r) next(r); rfree(r); free(t); }
void ok2(const char *t) { struct reader *r = rd(t); if (r) next(r); rfree(r); }
void ok3(void) { char t[4] = "abc"; struct reader *r = rd(t); if (r) next(r); rfree(r); }
