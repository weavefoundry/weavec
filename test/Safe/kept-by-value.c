// RFC 0069 amendment 1: a struct with WEAVEC_BORROWED members, given by value,
// may be kept in the struct of another parameter.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
struct source { size_t (*read)(void *user, unsigned char *buf, size_t n); void *WEAVEC_BORROWED user; };
struct decoder { struct source src; int n; };
int more(struct decoder *d);
void init(struct decoder *d, struct source WEAVEC_KEPT_BY(d) src);
void init(struct decoder *d, struct source src) { d->src = src; d->n = 0; }
void init2(struct decoder *d, struct source WEAVEC_KEPT_BY(d) src) { d->src.read = src.read; d->src.user = src.user; }
void init3(struct decoder *d, struct source WEAVEC_KEPT_BY(d) src) { *d = (struct decoder){.src = src, .n = 0}; }
void init4(struct decoder *d, size_t (*read)(void *, unsigned char *, size_t), void *WEAVEC_KEPT_BY(d) user) { d->src = (struct source){read, user}; }
void init5(struct decoder *d, struct source WEAVEC_KEPT_BY(d) src) { init(d, src); }
static void init6(struct decoder *d, struct source src) { d->src = src; }
void bad1(struct decoder *d, struct source src);
void bad1(struct decoder *d, struct source src) { d->src = src; }
void bad2(struct decoder *d, struct source src);
void bad2(struct decoder *d, struct source src) { init(d, src); }
void bad3(struct decoder *d, struct decoder *e, struct source WEAVEC_KEPT_BY(d) src);
// expected-error@+1 {{'src' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
void bad3(struct decoder *d, struct decoder *e, struct source WEAVEC_KEPT_BY(d) src) { e->src = src; (void)d; }
// expected-error@+1 {{'s' holds borrowed pointers (WEAVEC_BORROWED fields), and cannot be passed to 'init', which keeps it in a struct that is not this function's [weavec-safe:escape]}}
void bad4(struct decoder *d) { int x = 1; struct source s = {NULL, &x}; init(d, s); }
// expected-error@+1 {{'(struct source){NULL, &x}' points to local 'x', and cannot be passed to 'init', which keeps it in a struct that is not this function's [weavec-safe:escape]}}
void bad5(struct decoder *d) { int x = 1; init(d, (struct source){NULL, &x}); }
int ok1(size_t (*read)(void *, unsigned char *, size_t)) {
  char *t = strdup("abc"); if (!t) return 0;
  struct decoder d; init(&d, (struct source){read, t}); int r = more(&d); free(t); return r; }
int bad6(size_t (*read)(void *, unsigned char *, size_t)) {
  char *t = strdup("abc"); if (!t) return 0;
// expected-error@+1 {{'d' points into what 't' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  struct decoder d; init(&d, (struct source){read, t}); free(t); return more(&d); }
int bad7(size_t (*read)(void *, unsigned char *, size_t)) {
  char *t = strdup("abc"); if (!t) return 0;
  struct source s = {read, t};
// expected-error@+1 {{'d' points into what 't' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  struct decoder d; init6(&d, s); free(t); return more(&d); }
int ok2(struct source src) { struct decoder d; init(&d, src); return more(&d); }
int ok3(void *user) { struct source s = {NULL, user}; struct decoder d; init(&d, s); return more(&d); }
// expected-error@+1 {{'src' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
void bad8(struct decoder *d, const struct source *WEAVEC_KEPT_BY(d) src) { d->src = *src; }
struct plain { int a; };
// expected-error@+1 {{WEAVEC_KEPT_BY is on 'p', which is no pointer that is borrowed, nor a struct that holds one [weavec-safe:bad-annotation]}}
void bad9(struct decoder *d, struct plain WEAVEC_KEPT_BY(d) p) { d->n = p.a; }
static struct source kept;
// expected-error@+1 {{'src' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
void bad10(struct decoder *d, struct source WEAVEC_KEPT_BY(d) src) { kept = src; (void)d; }
// expected-error@+1 {{'e' is borrowed for this call and cannot be passed to 'init', which keeps it in a struct that is not this function's [weavec-safe:escape]}}
void bad11(struct decoder *d, struct decoder *e) { init(d, e->src); }
void bad12(struct decoder *d, void *user);
void bad12(struct decoder *d, void *user) { d->src = (struct source){NULL, user}; }
struct decoder *WEAVEC_OWNED ok4(void *user WEAVEC_LIFETIMEBOUND) { struct decoder *d = calloc(1, sizeof *d); if (d) init(d, (struct source){NULL, user}); return d; }
// expected-error@+1 {{what 'd' owns refers to local 'x', and cannot be returned [weavec-safe:escape]}}
struct decoder *WEAVEC_OWNED bad13(void) { int x = 1; struct decoder *d = calloc(1, sizeof *d); if (d) init(d, (struct source){NULL, &x}); return d; }
void bad14(struct decoder *d) { char t[4] = "abc"; d->src = (struct source){NULL, t}; }
