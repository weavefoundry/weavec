// RFC 0043 amendment 223: a function returns, and a global or its caller's
// object still points to a local of it, or to what that owned.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
struct cx { const char *WEAVEC_BORROWED b; const char *u; struct cx *WEAVEC_BORROWED up; int n; };
static const char *g; static struct cx gc; static const struct cx *cur;
void run(struct cx *c); int look(const char *);
// expected-error@+1 {{'g' still points to local 'b' when 'a1' returns, and the local is gone then [weavec-safe:escape]}}
void a1(void) { char b[2] = "a"; g = b; }
// expected-error@+1 {{'gc.b' still points to local 'b' when 'a2' returns, and the local is gone then [weavec-safe:escape]}}
void a2(void) { char b[2] = "a"; gc.b = b; }
// expected-error@+1 {{'c->b' still points to local 'b' when 'a3' returns, and the local is gone then [weavec-safe:escape]}}
void a3(struct cx *c) { char b[2] = "a"; c->b = b; }
// expected-error@+1 {{'c->u' still points to local 'b' when 'a4' returns, and the local is gone then [weavec-safe:escape]}}
void a4(struct cx *c) { char b[2] = "a"; c->u = b; }
void a5(struct cx *c) { char b[2] = "a"; c->b = b; run(c); c->b = NULL; }
void a6(void) { char b[2] = "a"; g = b; run(&gc); g = NULL; }
// expected-error@+1 {{'c->b' still points into what 'b' owned when 'a7' returns, and that was released [weavec-safe:escape]}}
void a7(struct cx *c) { char *b = strdup("a"); c->b = b; free(b); }
void a8(struct cx *c) { char *b = strdup("a"); c->b = b; free(b); c->b = NULL; }
void a9(struct cx *c) { char *b = strdup("a"); c->b = b; c->n = strlen(c->b); free(b); c->b = 0; }
// expected-error@+1 {{'c->b' still points to local 'b' when 'b1' returns, and the local is gone then [weavec-safe:escape]}}
int b1(struct cx *c, int k) { char b[2] = "a"; c->b = b; if (k) return -1; c->b = NULL; return 0; }
int b2(struct cx *c, int k) { char b[2] = "a"; const char *old = c->b; c->b = b; if (k) c->n++; c->b = old; return 0; }
int b3(struct cx *c, int k) { char b[2] = "a"; if (k) c->b = b; c->n = 1; if (k) c->b = NULL; return 0; }
int b4(struct cx *c, int k) { char *b = strdup("a"); if (k) { free(b); return 1; } c->b = b; free(b); c->b = "x"; return 0; }
void b5(struct cx *c) { struct cx in = {.up = c}; run(&in); c->n = in.n; }
void b6(struct cx *c) { static char s[2]; c->b = s; }
struct own { char *WEAVEC_OWNED buf; const char *WEAVEC_BORROWED at; };
void b7(struct own *o) { char *b = strdup("a"); free(o->buf); o->buf = b; o->at = b; }
void b8(struct own *o) { char *b = strdup("a"); free(o->buf); o->at = b; o->buf = b; }
void b9(struct own *o, bool k) { char *b = strdup("a"); if (k) { free(o->buf); o->buf = b; o->at = b; } else free(b); }
// expected-error@+1 {{'o->at' still points into what 'b' owned when 'c1' returns, and that was released [weavec-safe:escape]}}
void c1(struct own *o, bool k) { char *b = strdup("a"); o->at = b; if (k) { free(o->buf); o->buf = b; } else free(b); }
void c2(struct own *o) { char t[4]; { char u[2] = "a"; o->at = u; } o->at = o->buf; (void)t; }
void c3(struct own *o) { char t[4] = ""; char *e = t; o->at = e; e = o->buf; o->at = e; }
// expected-error@+1 {{'*out' still points to local 't' when 'c4' returns, and the local is gone then [weavec-safe:escape]}}
void c4(const char **out) { char t[4] = ""; *out = t; }
void c5(const char **out) { char t[4] = ""; const char *s = strchr(t, 'a'); *out = s ? "yes" : "no"; }
// expected-error@+1 {{'*out' still points to local 't' when 'c6' returns, and the local is gone then [weavec-safe:escape]}}
void c6(const char **out) { char t[4] = ""; const char *s = strchr(t, 'a'); *out = s; }
void c8(struct cx *c) { char t[4] = "1"; char *b = t; for (int i = 0; i < 3; i++) { c->b = b; run(c); } } 
void c9(struct cx *c) { char t[4] = "1"; char *b = t; for (int i = 0; i < 3; i++) { c->b = b; c->n++; } c->b = ""; } 
#include <weavec.h>
struct tok { int kind; const char *WEAVEC_BORROWED at; };
struct lex { const char *WEAVEC_BORROWED p; struct tok now; };
static struct tok *n3(struct lex *l) { l->now.at = l->p; return &l->now; }
static void set(struct tok *t, const char *s) { t->at = s; }
// expected-error@+1 {{redefinition of 'cur' as different kind of symbol}}
struct tok *cur(struct lex *l WEAVEC_LIFETIMEBOUND);
// expected-error@+1 {{called object type 'const struct cx *' is not a function or function pointer}}
void through1(struct lex *l) { char b[2] = "a"; struct tok *t = cur(l); t->at = b; }
// expected-error@+1 {{'t->at' still points to local 'b' when 'through2' returns, and the local is gone then [weavec-safe:escape]}}
void through2(struct lex *l) { char b[2] = "a"; struct tok *t = n3(l); t->at = b; }
// expected-error@+1 {{'t->at' still points to local 'b' when 'through6' returns, and the local is gone then [weavec-safe:escape]}}
void through6(struct lex *l) { char b[2] = "a"; struct tok *t = &l->now; t->at = b; }
// expected-error@+1 {{called object type 'const struct cx *' is not a function or function pointer}}
void through7(struct lex *l) { char *b = strdup("a"); struct tok *t = cur(l); t->at = b; free(b); }
