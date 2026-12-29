// RFC 0043 amendment 216: a struct that a function of the file returns, or
// fills, borrows what the function's parameters own, as a pointer that it
// returns does.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stddef.h>
#include <weavec.h>
struct slice { const char *WEAVEC_BORROWED WEAVEC_COUNTED_BY(length) at; size_t length; };
struct text { char *WEAVEC_OWNED WEAVEC_COUNTED_BY(length) at; size_t length; };
void text_fill(struct text *t);
void text_drop(struct text *WEAVEC_DROPS t);
void use(struct slice s);
static struct slice text_all(struct text *t) { return (struct slice){.at = t->at, .length = t->length}; }
struct slice text_ext(struct text *t WEAVEC_LIFETIMEBOUND);
static const char *text_ptr(struct text *t) { return t->at; }
// expected-error@+1 {{'s' was taken from 't' before the call to 'text_drop', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
struct slice b7(void) { struct text t = {0}; text_fill(&t); struct slice s = text_all(&t); text_drop(&t); return s; }
// expected-error@+1 {{'s' was taken from 't' before the call to 'text_drop', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
struct slice b71(struct text *t) { struct slice s = text_all(t); text_drop(t); return s; }
// expected-error@+1 {{'s' was taken from 't' before the call to 'text_drop', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
void b72(struct text *t) { struct slice s = text_all(t); text_drop(t); use(s); }
// expected-error@+1 {{'s' was taken from 't' before the call to 'text_drop', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
void b73(struct text *t) { struct slice s = {.at = t->at, .length = t->length}; text_drop(t); use(s); }
// expected-error@+1 {{'s' was taken from 't' before the call to 'text_drop', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
struct slice b74(struct text *t) { struct slice s = {.at = t->at, .length = t->length}; text_drop(t); return s; }
// expected-error@+1 {{'s' was taken from 't' before the call to 'text_drop', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
void b75(void) { struct text t = {0}; text_fill(&t); struct slice s = text_all(&t); text_drop(&t); use(s); }
// expected-error@+1 {{'s' was taken from 't' before the call to 'text_drop', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
const char *b76(void) { struct text t = {0}; text_fill(&t); const char *s = text_ptr(&t); text_drop(&t); return s; }
// expected-error@+2 {{'s' holds borrowed pointers (WEAVEC_BORROWED fields), and cannot be returned [weavec-safe:escape]}}
// expected-error@+1 {{'s' was taken from 't' before the call to 'text_drop', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
struct slice b77(void) { struct text t = {0}; text_fill(&t); struct slice s = text_ext(&t); text_drop(&t); return s; }
// expected-error@+1 {{'s' was taken from 't' before the call to 'text_drop', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
struct slice b78(void) { struct text t = {0}; text_fill(&t); struct slice s = {.at = t.at, .length = t.length}; text_drop(&t); return s; }
static const char *other;
static const char *either(struct text *t, int n) { return n ? t->at : other; }
const char *d1(void) { struct text t = {0}; text_fill(&t); const char *s = either(&t, 1); text_drop(&t); return s; }
static struct slice eithers(struct text *t, int n) { if (n) return (struct slice){.at = other, .length = 0}; return (struct slice){.at = t->at, .length = t->length}; }
// expected-error@+1 {{'s' was taken from 't' before the call to 'text_drop', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
struct slice d2(void) { struct text t = {0}; text_fill(&t); struct slice s = eithers(&t, 1); text_drop(&t); return s; }
static struct slice filled(struct text *t) { struct slice s = {0}; s.at = t->at; s.length = t->length; return s; }
// expected-error@+1 {{'s' was taken from 't' before the call to 'text_drop', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
struct slice d3(void) { struct text t = {0}; text_fill(&t); struct slice s = filled(&t); text_drop(&t); return s; }
static void out(struct text *t, struct slice *o) { o->at = t->at; o->length = t->length; }
// expected-error@+1 {{'s' was taken from 't' before the call to 'text_drop', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
struct slice d4(void) { struct text t = {0}; text_fill(&t); struct slice s; out(&t, &s); text_drop(&t); return s; }
struct doc { struct text t; struct slice all; };
void d5(struct doc *d) { d->all = text_all(&d->t); text_drop(&d->t); use(d->all); }
static struct slice two(struct text *t) { return text_all(t); }
// expected-error@+1 {{'s' was taken from 't' before the call to 'text_drop', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
struct slice d6(void) { struct text t = {0}; text_fill(&t); struct slice s = two(&t); text_drop(&t); return s; }
struct slice d7(struct text *t) { return two(t); }
struct pair { struct slice a, b; };
static struct pair pr(struct text *t, struct text *u) { return (struct pair){text_all(t), {.at = u->at, .length = u->length}}; }
// expected-error@+1 {{'s' was taken from 't' before the call to 'text_drop', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
struct pair d8(struct text *q) { struct text t = {0}; text_fill(&t); struct pair s = pr(q, &t); text_drop(&t); return s; }
// expected-error@+1 {{'s' was taken from 't' before the call to 'text_drop', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
struct pair d9(struct text *q) { struct text t = {0}; text_fill(&t); struct pair s = pr(&t, q); text_drop(&t); return s; }
static void out2(struct text *t, struct slice *o) { out(t, o); }
// expected-error@+1 {{'s' was taken from 't' before the call to 'text_drop', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
struct slice d10(void) { struct text t = {0}; text_fill(&t); struct slice s; out2(&t, &s); text_drop(&t); return s; }
struct slice d11(struct text *t) { struct slice s; out2(t, &s); return s; }
void slice_set(struct slice *o, const char *WEAVEC_KEPT_BY(o) WEAVEC_COUNTED_BY(n) s, size_t n);
static void out3(struct text *t, struct slice *o) { slice_set(o, t->at, t->length); }
// expected-error@+1 {{'s' was taken from 't' before the call to 'text_drop', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
struct slice d12(void) { struct text t = {0}; text_fill(&t); struct slice s = {0}; out3(&t, &s); text_drop(&t); return s; }
// expected-error@+1 {{'length' bounds 'at' and is assigned without it [weavec-safe:counted-pair]}}
static void out4(struct text *t, struct slice *o) { const char *p = t->at; if (p) o->at = p; o->length = t->length; }
// expected-error@+1 {{'s' was taken from 't' before the call to 'text_drop', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
struct slice d13(void) { struct text t = {0}; text_fill(&t); struct slice s = {0}; out4(&t, &s); text_drop(&t); return s; }
void d14(struct text *t) { struct slice s = {0}; out4(t, &s); use(s); }
void d15(struct text *t) { struct slice s = {0}; out4(t, &s); text_drop(t); s = (struct slice){0}; out4(t, &s); use(s); }
