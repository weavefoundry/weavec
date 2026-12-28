// RFC 0072 §2: a function may give its caller an owner of a block that refers to
// what it was given, by an out parameter: `split(text, &lines)`. The caller's
// `lines` borrows from `text`, and goes nowhere that outlives it.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include "Inputs/elements-borrowed-out.h"
// Declared in a header.
int a(struct lx *l, const char *WEAVEC_KEPT_BY(l) t) { return next(&l->at, t); }
// expected-error@+1 {{'t' is borrowed for this call and cannot be passed to 'next', which keeps it where it outlives this call [weavec-safe:escape]}}
int b(struct lx *l, const char *t) { return next(&l->at, t); }
// expected-error@+1 {{'t' is borrowed for this call and cannot be passed to 'next', which keeps it where it outlives this call [weavec-safe:escape]}}
int c(struct lx *l, const char *t) { return next(&l->plain, t); }
int d(const char *t) { struct lx l = {0}; return next(&l.at, t); }
// expected-error@+1 {{'t' is borrowed for this call and cannot be passed to 'split', which keeps it where it outlives this call [weavec-safe:escape]}}
int bad4(char *t, char *WEAVEC_BORROWED *WEAVEC_OWNED *out) { return split(t, out); }
int ok4(char *WEAVEC_KEPT_BY(out) t, char *WEAVEC_BORROWED *WEAVEC_OWNED *out) { return split(t, out); }
// expected-error@+1 {{what 'l' owns refers to 't', which is borrowed for this call, and cannot be returned [weavec-safe:escape]}}
char *WEAVEC_BORROWED *WEAVEC_OWNED bad5(char *t) { char *WEAVEC_BORROWED *WEAVEC_OWNED l = NULL; split(t, &l); return l; }
char *WEAVEC_BORROWED *WEAVEC_OWNED ok5(char *t WEAVEC_LIFETIMEBOUND) { char *WEAVEC_BORROWED *WEAVEC_OWNED l = NULL; split(t, &l); return l; }
// expected-error@+1 {{what 'l' owns refers to local 'b', and cannot be returned [weavec-safe:escape]}}
char *WEAVEC_BORROWED *WEAVEC_OWNED bad6(void) { char b[] = "a b"; char *WEAVEC_BORROWED *WEAVEC_OWNED l = NULL; split(b, &l); return l; }
// expected-error@+1 {{'t' is borrowed for this call and cannot be passed to 'split', which keeps it where it outlives this call [weavec-safe:escape]}}
int bad7(char *t, struct s *s) { free(s->items); s->items = NULL; return split(t, &s->items); }
int ok7(char *WEAVEC_KEPT_BY(s) t, struct s *s) { free(s->items); s->items = NULL; return split(t, &s->items); }
// expected-error@+1 {{'l.at' points into what 't' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
int b1(void) { char *t = strdup("a"); if (!t) return 1; struct lx l = {0}; next(&l.at, t); free(t); return l.at[0]; }
// expected-error@+1 {{'s.items[...]' points into what 't' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
int b3(void) { char *t = strdup("a"); if (!t) return 1; struct s s = {0}; split(t, &s.items); free(t); int r = s.items ? s.items[0][0] : 0; free(s.items); return r; }
int o3(void) { char *t = strdup("a"); if (!t) return 1; struct s s = {0}; split(t, &s.items); int r = s.items ? s.items[0][0] : 0; free(t); free(s.items); return r; }
// expected-error@+1 {{'l' points into what 't' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
int b4(void) { char *t = strdup("a"); if (!t) return 1; char *WEAVEC_BORROWED *WEAVEC_OWNED l = NULL; split(t, &l); free(t); eats(l); return 0; }
// expected-error@+1 {{'t' is borrowed for this call and 'eat' may keep it: the pointers that parameter 'v' points to are not WEAVEC_BORROWED [weavec-safe:escape]}}
int b5(char *t) { char *WEAVEC_BORROWED *WEAVEC_OWNED l = NULL; split(t, &l); eat(l); return 0; }
// expected-error@+1 {{what 'l' owns refers to 't', which is borrowed for this call, and cannot be stored where it outlives the call [weavec-safe:escape]}}
int b6(char *t, struct s *s) { char *WEAVEC_BORROWED *WEAVEC_OWNED l = NULL; split(t, &l); free(s->items); s->items = l; return 0; }
int o6(char *WEAVEC_KEPT_BY(s) t, struct s *s) { char *WEAVEC_BORROWED *WEAVEC_OWNED l = NULL; split(t, &l); free(s->items); s->items = l; return 0; }
// expected-error@+1 {{'t' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
int b7(char *t) { char *WEAVEC_BORROWED *WEAVEC_OWNED l = NULL; split(t, &l); if (l) g = l[0]; free(l); return 0; }
// expected-error@+1 {{'t' is borrowed for this call and cannot be returned [weavec-safe:escape]}}
char *b8(char *t) { char *WEAVEC_BORROWED *WEAVEC_OWNED l = NULL; split(t, &l); char *r = l ? l[0] : NULL; free(l); return r; }
int o7(char *t) { char *WEAVEC_BORROWED *WEAVEC_OWNED l = NULL; split(t, &l); int r = l ? l[0][0] : 0; free(l); return r; }
int o8(char *a, char *b) { char *WEAVEC_BORROWED *WEAVEC_OWNED l = NULL; split(a, &l); free(l); l = NULL; split(b, &l); free(l); return 0; }
// expected-error@+1 {{what 'l' owns refers to 'a', which is borrowed for this call, and cannot be stored where it outlives the call [weavec-safe:escape]}}
int b9(char *a, char *WEAVEC_BORROWED *WEAVEC_OWNED *out) { char *WEAVEC_BORROWED *WEAVEC_OWNED l = NULL; split(a, &l); *out = l; return 0; }
// expected-error@+1 {{'m' points into what 't' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
int b10(void) { char *t = strdup("a"), *u = strdup("b"); if (!t || !u) { free(t); free(u); return 1; } char *WEAVEC_BORROWED *WEAVEC_OWNED l = NULL; split(t, &l); char *WEAVEC_BORROWED *WEAVEC_OWNED m = l; free(t); int r = m ? m[0][0] : 0; free(m); free(u); return r; }
int o10(void) { char *t = strdup("a"), *u = strdup("b"); if (!t || !u) { free(t); free(u); return 1; } char *WEAVEC_BORROWED *WEAVEC_OWNED l = NULL; split(t, &l); free(l); l = NULL; free(t); split(u, &l); int r = l ? l[0][0] : 0; free(l); free(u); return r; }
// In this file alone: what `text` is kept by is seen.
struct lexer { const char *WEAVEC_BORROWED at; int line; };
struct lexer *WEAVEC_OWNED lexer_new(const char *src WEAVEC_LIFETIMEBOUND);
struct keep { struct lexer *WEAVEC_OWNED lx; };
void set1(struct keep *k, const char *t) { free(k->lx); k->lx = lexer_new(t); }
void set3(struct keep *k, const char *t) { struct lexer *l = malloc(sizeof *l); if (!l) return; l->at = t; l->line = 0; free(k->lx); k->lx = l; }
// expected-error@+1 {{'k.lx->at' points into what 't' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
int c1(void) { char *t = strdup("a"); if (!t) return 1; struct keep k = {0}; set1(&k, t); free(t); int c = k.lx ? k.lx->at[0] : 0; free(k.lx); return c; }
// expected-error@+1 {{'k.lx->at' points into what 't' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
int c3(void) { char *t = strdup("a"); if (!t) return 1; struct keep k = {0}; set3(&k, t); free(t); int c = k.lx ? k.lx->at[0] : 0; free(k.lx); return c; }
int c4(void) { char *t = strdup("a"); if (!t) return 1; struct keep k = {0}; set3(&k, t); int c = k.lx ? k.lx->at[0] : 0; free(t); free(k.lx); return c; }
// expected-error@+1 {{'k' holds borrowed pointers (WEAVEC_BORROWED fields), and cannot be returned [weavec-safe:escape]}}
struct keep c5(void) { char b[4] = "a"; struct keep k = {0}; set3(&k, b); return k; }
static int splits(char *text, char *WEAVEC_BORROWED *WEAVEC_OWNED *out) { char **v = calloc(2, sizeof *v); if (!v) return 1; v[0] = text; *out = v; return 0; }
// expected-error@+1 {{'v' points into what 't' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
int c6(void) { char *t = strdup("a"); if (!t) return 1; char *WEAVEC_BORROWED *WEAVEC_OWNED v = NULL; splits(t, &v); free(t); int c = v ? v[0][0] : 0; free(v); return c; }
// expected-error@+1 {{'v' points into what 't' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
int c7(void) { char *t = strdup("a"); if (!t) return 1; char **WEAVEC_OWNED v = NULL; splits(t, &v); free(t); int c = v ? v[0][0] : 0; free(v); return c; }
// expected-error@+1 {{what 'v' owns refers to local 't', and cannot be returned [weavec-safe:escape]}}
char **WEAVEC_OWNED c8(void) { char t[3] = "a"; char **WEAVEC_OWNED v = NULL; splits(t, &v); return v; }
