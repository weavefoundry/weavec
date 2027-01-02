// RFC 0069 §1: where WEAVEC_KEPT_BY may stand, and whom it may name.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <weavec.h>
struct lexer {
  const char *WEAVEC_BORROWED at;
};
struct plain {
  const char *at;
};
struct opaque;
// (What an opaque struct holds, its own file checks.)
void ok(struct opaque *o, const char *WEAVEC_KEPT_BY(o) s);
// expected-error@+1 {{WEAVEC_KEPT_BY on 's' names no other parameter of 'no_such' [weavec-safe:bad-annotation]}}
void no_such(struct lexer *lx, const char *WEAVEC_KEPT_BY(ly) s);
// expected-error@+1 {{WEAVEC_KEPT_BY on 's' names 'p', whose struct has no WEAVEC_BORROWED member to keep it in [weavec-safe:bad-annotation]}}
void holds_none(struct plain *p, const char *WEAVEC_KEPT_BY(p) s);
// expected-error@+1 {{WEAVEC_KEPT_BY on 's' names 'lx', which is no pointer to a struct, or to pointers, that the function may change [weavec-safe:bad-annotation]}}
void changes_none(const struct lexer *lx, const char *WEAVEC_KEPT_BY(lx) s);
// expected-error@+1 {{WEAVEC_KEPT_BY is on 's', which is no pointer that is borrowed, nor a struct that holds one [weavec-safe:bad-annotation]}}
void owns(struct lexer *lx, char *WEAVEC_KEPT_BY(lx) WEAVEC_OWNED s);
// expected-error@+1 {{WEAVEC_KEPT_BY on 'lx' names no other parameter of 'itself' [weavec-safe:bad-annotation]}}
void itself(struct lexer *WEAVEC_KEPT_BY(lx) lx);
// expected-error@+1 {{WEAVEC_KEPT_BY is on a result, and is for a parameter [weavec-safe:bad-annotation]}}
const char *WEAVEC_KEPT_BY(lx) result(struct lexer *lx);
struct holder {
// expected-error@+1 {{WEAVEC_KEPT_BY is for a parameter [weavec-safe:bad-annotation]}}
  const char *WEAVEC_KEPT_BY(x) p;
};
int read(const struct holder *h) { return h->p != 0; }
// expected-error@+1 {{WEAVEC_KEPT_BY is on a number, and is for a pointer [weavec-safe:bad-annotation]}}
void number(struct lexer *lx, int WEAVEC_KEPT_BY(lx) n);
// expected-error@+1 {{WEAVEC_KEPT_BY on 'p' names 'n', which is no pointer to a struct, or to pointers, that the function may change [weavec-safe:bad-annotation]}}
void by_number(int n, const char *WEAVEC_KEPT_BY(n) p);
