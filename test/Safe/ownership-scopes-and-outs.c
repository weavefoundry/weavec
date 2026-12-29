// RFC 0043 amendment 220: a borrow of a local ends with its scope, and what a
// call stores in a pointer of its caller is a borrow of what it was given (RFC
// 0069 amendment 7: in several of them).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <weavec.h>
struct rec { char *WEAVEC_OWNED name; int id; struct rec *WEAVEC_OWNED next; };
struct tab { struct rec *WEAVEC_OWNED head; };
static void rec_clear(struct rec *r) { free(r->name); r->name = NULL; }
void ext(struct tab *t);
void name_kept(const struct rec *WEAVEC_KEPT_BY(out) r, const char *WEAVEC_BORROWED *out);
bool find_kept(struct tab *WEAVEC_KEPT_BY(out) t, int id, struct rec *WEAVEC_BORROWED *out);
static bool find(struct tab *t, int id, struct rec **out) { for (struct rec *r = t->head; r; r = r->next) if (r->id == id) { *out = r; return true; } return false; }
static int first(const struct tab *t, const char **name, int *id) { if (!t->head) return 0; *name = t->head->name; *id = t->head->id; return 1; }
static void pop(struct tab *t) { struct rec *r = t->head; if (!r) return; t->head = r->next; free(r->name); free(r); }
static const char *word(const char *s, const char **end) { while (*s == ' ') s++; const char *e = s; while (*e && *e != ' ') e++; *end = e; return s; }
static void literal(const char **out) { *out = "none"; }
// expected-error@+1 {{'q' was taken from 'r' before the call to 'rec_clear', which may release or replace what 'r' owns [weavec-safe:stale-borrow]}}
int a1(struct rec *r) { const char *q; name_kept(r, &q); rec_clear(r); return q[0]; }
int a2(struct rec *r) { const char *q; name_kept(r, &q); int k = q[0]; rec_clear(r); return k; }
// expected-error@+1 {{'r' was taken from 't' before the call to 'pop', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
int a3(struct tab *t) { struct rec *r = NULL; if (!find(t, 3, &r)) return 0; pop(t); return r->id; }
int a4(struct tab *t) { struct rec *r = NULL; if (!find(t, 3, &r)) return 0; int k = r->id; pop(t); return k; }
// expected-error@+1 {{'r' was taken from 't' before the call to 'ext', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
int a5(struct tab *t) { struct rec *r; if (!find_kept(t, 3, &r)) return 0; ext(t); return r->id; }
int a6(struct tab *t) { struct rec *r; if (!find_kept(t, 3, &r)) return 0; r->id++; ext(t); if (!find_kept(t, 4, &r)) return 0; return r->id; }
int a7(struct tab *t) { const char *n; int id; if (!first(t, &n, &id)) return 0; pop(t); return id; }
// expected-error@+1 {{'n' was taken from 't' before the call to 'pop', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
int a8(struct tab *t) { const char *n; int id; if (!first(t, &n, &id)) return 0; pop(t); return n ? n[0] : 0; }
int a9(struct tab *t) { int k = 0; const char *n; int id; while (first(t, &n, &id)) { k += n ? n[0] : 0; pop(t); } return k; }
int b1(struct rec *r) { char *end; long v = strtol(r->name, &end, 10); if (*end) v = 0; rec_clear(r); return (int)v; }
// expected-error@+1 {{'end' was taken from 'r' before the call to 'rec_clear', which may release or replace what 'r' owns [weavec-safe:stale-borrow]}}
int b2(struct rec *r) { char *end; long v = strtol(r->name, &end, 10); rec_clear(r); return *end + (int)v; }
int b3(const char *s) { int n = 0; const char *e; for (const char *w = word(s, &e); *w; w = word(e, &e)) n++; return n; }
// expected-error@+2 {{'e' was taken from 'r' before the call to 'rec_clear', which may release or replace what 'r' owns [weavec-safe:stale-borrow]}}
// expected-error@+1 {{'w' was taken from 'r' before the call to 'rec_clear', which may release or replace what 'r' owns [weavec-safe:stale-borrow]}}
int b4(struct rec *r) { const char *e; const char *w = word(r->name, &e); rec_clear(r); return (int)(e - w); }
int b5(struct rec *r) { const char *e = r->name; literal(&e); return e[0]; }
int b6(struct tab *a, struct tab *b) { struct rec *r = NULL; if (!find(a, 3, &r)) return 0; pop(b); return r->id; }
// expected-error@+1 {{'q' points to 'r', which is gone: its scope has ended [weavec-safe:stale-borrow]}}
int c1(void) { const struct rec *q; { struct rec r = {.id = 7}; q = &r; } return q->id; }
// expected-error@+1 {{'q' points to 'y', which is gone: its scope has ended [weavec-safe:stale-borrow]}}
int c2(int k) { int x = 1; int *q = &x; if (k) { int y = 2; q = &y; } return *q; }
int c3(int k) { int x = 1; int *q = &x; if (k) { int y = 2; q = &y; *q = 4; q = &x; } return *q; }
// expected-error@+1 {{'s' points to 'buf', which is gone: its scope has ended [weavec-safe:stale-borrow]}}
int c4(int k) { const char *s = "a"; if (k) { char buf[4] = "b"; s = buf; } return s[0]; }
// expected-error@+1 {{'s' points to 'buf', which is gone: its scope has ended [weavec-safe:stale-borrow]}}
int c5(int k) { const char *s = "a"; if (k) { char buf[4] = "b"; s = buf + 1; } return s[0]; }
// expected-error@+1 {{'s' points to 'buf', which is gone: its scope has ended [weavec-safe:stale-borrow]}}
int c6(int k) { const char *s = "a"; for (int i = 0; i < k; i++) { char buf[4] = "b"; if (s[0] == 'b') return 1; s = buf; } return 0; }
int c7(int k) { const char *s = "a"; for (int i = 0; i < k; i++) { char buf[4] = "b"; s = buf; if (s[0] == 'b') return 1; } return 0; }
// expected-error@+2 {{'best' points to 'r', which is gone: its scope has ended [weavec-safe:stale-borrow]}}
// expected-error@+1 {{'best' points to 'r', which is gone: its scope has ended [weavec-safe:stale-borrow]}}
int c8(int k) { struct rec *best = NULL; for (int i = 0; i < k; i++) { struct rec r = {.id = i}; if (!best || best->id < i) best = &r; } return best ? best->id : 0; }
int c9(int k) { switch (k) { case 1: { int y = 3; int *p = &y; return *p; } default: { int z = 4; int *p = &z; return *p; } } }
// expected-error@+1 {{'q' points to 'r', which is gone: its scope has ended [weavec-safe:stale-borrow]}}
int d1(void) { const struct rec *q; { struct rec r = {.id = 7}; const struct rec *w = &r; q = w; } return q->id; }
// expected-error@+1 {{'q' points to 'a', which is gone: its scope has ended [weavec-safe:stale-borrow]}}
int d2(int k) { int *q; { int a[3] = {0}; q = &a[k % 3]; } return *q; }
struct bag { int *WEAVEC_BORROWED p; };
// expected-error@+1 {{'b.p' points to 'y', which is gone: its scope has ended [weavec-safe:stale-borrow]}}
int d3(void) { struct bag b; { int y = 2; b.p = &y; } return *b.p; }
int d4(void) { struct bag b; int y = 2; { b.p = &y; } return *b.p; }
struct sl { const char *WEAVEC_BORROWED p; size_t n; };
bool sl_kept(struct tab *WEAVEC_KEPT_BY(out) t, int id, struct sl *out);
int e1(struct tab *t) { struct sl s = {0}; if (!sl_kept(t, 3, &s)) return 0; int k = s.p[0]; if (!sl_kept(t, 4, &s)) return 0; return k + s.p[0]; }
// expected-error@+1 {{'s.p' was taken from 't' before the call to 'ext', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
int e2(struct tab *t) { struct sl s = {0}; if (!sl_kept(t, 3, &s)) return 0; ext(t); return s.p[0]; }
// expected-error@+1 {{'a' was taken from 't' before the call to 'find_kept', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
int e3(struct tab *t) { struct rec *a, *b; if (!find_kept(t, 3, &a) || !find_kept(t, 4, &b)) return 0; return a->id; }
int e4(struct tab *t) { struct rec *a, *b; if (!find(t, 3, &a) || !find(t, 4, &b)) return 0; return a->id + b->id; }
int e5(struct tab *t) { struct rec *r = NULL; int k = 0; for (int i = 0; i < 4; i++) if (find_kept(t, i, &r)) k += r->id; return k; }
static void split(const char *s, const char **a, const char **b) { *a = s; const char *c = strchr(s, ':'); *b = c ? c + 1 : s; }
int e6(struct rec *r) { const char *a, *b; split(r->name, &a, &b); int k = a[0] + b[0]; rec_clear(r); return k; }
// expected-error@+1 {{'b' was taken from 'r' before the call to 'rec_clear', which may release or replace what 'r' owns [weavec-safe:stale-borrow]}}
int e7(struct rec *r) { const char *a, *b; split(r->name, &a, &b); rec_clear(r); return b[0]; }
// expected-error@+1 {{'b' may point to local 'buf', and cannot be returned: it is gone when 'g1' returns [weavec-safe:escape]}}
const char *g1(void) { char buf[8] = "a:b"; const char *a, *b; split(buf, &a, &b); return b; }
// expected-error@+1 {{'b' points to 'buf', which is gone: its scope has ended [weavec-safe:stale-borrow]}}
int g2(int k) { const char *a = "", *b = ""; if (k) { char buf[8] = "a:b"; split(buf, &a, &b); } return b[0]; }
// expected-error@+1 {{'b' points to 'buf', which is gone: its scope has ended [weavec-safe:stale-borrow]}}
int g3(int k) { const char *b = ""; if (k) { char buf[8] = "a:b"; b = strchr(buf, ':'); } return b[0]; }
int g4(int k) { int n = 0; if (k) { char buf[8] = "a:b"; const char *b = strchr(buf, ':'); n = b[1]; } return n; }
struct small { char in[8]; char *WEAVEC_OWNED at; };
static const char *text_of(const struct small *s) { return s->at ? s->at : s->in; }
// expected-error@+1 {{'b' points to 's', which is gone: its scope has ended [weavec-safe:stale-borrow]}}
int g5(int k) { const char *b = ""; { struct small s = {.in = "x"}; b = text_of(&s); k += b[0]; } return b[0] + k; }
struct holder { struct small s; };
static const char *name_in(const struct holder *h) { return h->s.at; }
int g6(struct holder *o) { const char *b = ""; { struct holder s = {.s.in = "x"}; b = name_in(&s); o->s.in[0] = 'x'; } return b == NULL; }
void split3(const char *WEAVEC_KEPT_BY(a) WEAVEC_KEPT_BY(b) s, const char *WEAVEC_BORROWED *a, const char *WEAVEC_BORROWED *b);
// expected-error@+1 {{'b' was taken from 'r' before the call to 'rec_clear', which may release or replace what 'r' owns [weavec-safe:stale-borrow]}}
int h1(struct rec *r) { const char *a, *b; split3(r->name, &a, &b); rec_clear(r); return b[0]; }
int h2(struct rec *r) { const char *a, *b; split3(r->name, &a, &b); int k = b[0]; rec_clear(r); return k; }
void h3(const char *s, const char **g) { const char *a; split3(s, &a, g); }
void h4(const char *s, const char **g) { const char *a; split3(s, g, &a); }
static void h5(const char *s, const char **g) { const char *a; split3(s, g, &a); }
int h6(struct rec *r) { const char *a; h5(r->name, &a); int k = a[0]; rec_clear(r); return k; }
// expected-error@+1 {{'a' was taken from 'r' before the call to 'rec_clear', which may release or replace what 'r' owns [weavec-safe:stale-borrow]}}
int h7(struct rec *r) { const char *a; h5(r->name, &a); rec_clear(r); return a[0]; }
struct kv { const char *WEAVEC_BORROWED k; const char *WEAVEC_BORROWED v; };
static bool parse(const char *s, struct kv *kv, const char **rest) { const char *c = strchr(s, '='); if (!c) return false; kv->k = s; kv->v = c + 1; const char *e = strchr(c, ';'); *rest = e ? e + 1 : ""; return true; }
int h8(const char *s) { int n = 0; struct kv kv; while (parse(s, &kv, &s)) n += kv.k[0]; return n; }
// expected-error@+1 {{'kv.v' was taken from 'r' before the call to 'rec_clear', which may release or replace what 'r' owns [weavec-safe:stale-borrow]}}
int h9(struct rec *r) { struct kv kv; const char *rest; if (!parse(r->name, &kv, &rest)) return 0; rec_clear(r); return kv.v[0]; }
