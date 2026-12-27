// RFC 0066 amendment 4: a function of another file that is given only a pointer
// to numbers releases nothing that its caller owns.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <weavec.h>
#include <stdlib.h>
struct memory { size_t bytes; };
struct state { struct memory memory; char *WEAVEC_OWNED WEAVEC_COUNTED_BY(room) name; size_t room; };
extern struct state *shared;
void count(struct memory *m, size_t size);
void handle(void *p);
void taker(struct state *s);
void ok1(struct state *WEAVEC_PRESERVES s) { count(&s->memory, 8); }
// expected-error@+1 {{'s' is WEAVEC_PRESERVES, and 'bad1' calls 'taker', which may release what 's' owns [weavec-safe:owner-path]}}
void bad1(struct state *WEAVEC_PRESERVES s) { taker(s); }
// expected-error@+1 {{'s' is WEAVEC_PRESERVES, and 'bad2' calls 'handle', which may release what 's' owns [weavec-safe:owner-path]}}
void bad2(struct state *WEAVEC_PRESERVES s) { handle(s); }
static void counts(struct state *s) { count(&s->memory, 8); }
void ok3(struct state *s) { char *n = s->name; if (!n) return; counts(s); if (s->room) n[0] = 1; }
static void takes(struct state *s) { count(&s->memory, 8); taker(shared); }
// expected-error@+1 {{'n' was taken from 's' before the call to 'takes', which may release or replace what 's' owns [weavec-safe:stale-borrow]}}
void bad3(struct state *s) { char *n = s->name; if (!n) return; takes(s); if (s->room) n[0] = 1; }
