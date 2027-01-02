// RFC 0043 amendment 220: a pointer that a call set to a local, returned.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <string.h>
#include <weavec.h>
static void two(const char *s, const char **a) { *a = s; }
// expected-error@+1 {{'a' may point to local 'buf', and cannot be returned: it is gone when 'g0' returns [weavec-safe:escape]}}
const char *g0(void) { char buf[8] = "a:b"; const char *a; two(buf, &a); return a; }
// expected-error@+1 {{'a' may point to local 'buf', and cannot be returned: it is gone when 'g1' returns [weavec-safe:escape]}}
const char *g1(void) { char buf[8] = "a:b"; const char *a = NULL; two(buf, &a); return a; }
const char *g2(const char *s) { const char *a = NULL; two(s, &a); return a; }
#include <stdlib.h>
#include <stdbool.h>
// expected-error@+1 {{'r' may point to local 'b', and cannot be returned: it is gone when 'r0' returns [weavec-safe:escape]}}
char *r0(int c) { char b[4] = "a"; char *r = NULL; if (c) r = b; return r; }
// expected-error@+1 {{'r' may point to local 'b', and cannot be returned: it is gone when 'r1' returns [weavec-safe:escape]}}
char *r1(int c, char *o) { char b[4] = "a"; char *r = o; if (c) r = b; return r; }
// expected-error@+1 {{'end' may point to local 'b', and cannot be returned: it is gone when 'r2' returns [weavec-safe:escape]}}
const char *r2(void) { char b[4] = "12"; char *end; strtol(b, &end, 10); return end; }
long r3(void) { char b[4] = "12"; char *end; return strtol(b, &end, 10); }
static void seta(const char **a) { *a = "x"; }
const char *r4(void) { char b[4] = "12"; const char *a; two(b, &a); seta(&a); return a; }
struct rec { char *WEAVEC_OWNED name; int id; };
static void name_of(const struct rec *r, const char **n) { *n = r->name; }
static void self(const struct rec *r, const struct rec **n) { *n = r; }
// expected-error@+1 {{'q' may point to local 'r', and cannot be returned: it is gone when 'r5' returns [weavec-safe:escape]}}
const struct rec *r5(void) { struct rec r = {.id = 1}; const struct rec *q; self(&r, &q); return q; }
struct out { const char *n; };
void r6(struct rec *o, const char **out) { struct rec r = {.id = 1}; r.name = strdup("a"); const char *q; name_of(&r, &q); o->id = q ? q[0] : 0; free(o->name); o->name = r.name; }
