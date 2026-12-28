// RFC 0072 §2: a struct that owns an array of borrowed pointers, or of structs
// that hold some, is a view of what was stored there: it may be made of what
// was lent, and leaves the function only in a result that says so.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -w -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include "Inputs/elements-borrowed-containers.h"
// expected-error@+1 {{'n' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
void b1(struct node *n) { struct queue q = {0}; push(&q, n); keep = q.items[0]; free(q.items); }
// expected-error@+1 {{'q' holds borrowed pointers (WEAVEC_BORROWED fields), and cannot be stored where it outlives the call [weavec-safe:escape]}}
void b2(struct node *n) { struct queue q = {0}; push(&q, n); keep = top(&q); free(q.items); }
// expected-error@+1 {{'n' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
void b3(struct node *n) { struct queue q = {0}; push(&q, n); gq = q; }
// expected-error@+3 {{'n' is borrowed for this call and what reads it by the pointer that is stored here may keep it [weavec-safe:escape]}}
// expected-error@+2 {{'gv' is released by 'free' and is not an owner [weavec-safe:owner-source]}}
// expected-error@+1 {{'q.items' goes out of scope while it may still own its block [weavec-safe:owner-leak]}}
void b4(struct node *n) { struct queue q = {0}; push(&q, n); free(gv); gv = q.items; }
// expected-error@+1 {{'n' is borrowed for this call and cannot be returned [weavec-safe:escape]}}
struct queue b5(struct node *n) { struct queue q = {0}; push(&q, n); return q; }
struct queue g5(struct node *n WEAVEC_LIFETIMEBOUND) { struct queue q = {0}; push(&q, n); return q; }
// expected-error@+1 {{'q' holds borrowed pointers (WEAVEC_BORROWED fields), and cannot be stored where it outlives the call [weavec-safe:escape]}}
void b6(void) { struct node l = {0}; struct queue q = {0}; push(&q, &l); keep = q.items[0]; free(q.items); }
// expected-error@+1 {{'q' holds borrowed pointers (WEAVEC_BORROWED fields), and cannot be returned [weavec-safe:escape]}}
struct queue b7(struct node *n WEAVEC_LIFETIMEBOUND) { struct node l = {0}; struct queue q = {0}; push(&q, n); push(&q, &l); return q; }
// expected-error@+1 {{'s' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
void b8(const char *WEAVEC_COUNTED_BY(n) s, size_t n) { struct slices v = split(s, n); if (v.count) kept = v.items[0].text; free(v.items); }
// expected-error@+1 {{'s' is borrowed for this call and cannot be returned [weavec-safe:escape]}}
struct slices b9(const char *WEAVEC_COUNTED_BY(n) s, size_t n) { struct slices v = split(s, n); return v; }
// expected-error@+1 {{'s' is borrowed for this call and cannot be returned [weavec-safe:escape]}}
struct slices b10(const char *WEAVEC_COUNTED_BY(n) s, size_t n) { return split(s, n); }
struct slices g10(const char *WEAVEC_COUNTED_BY(n) s WEAVEC_LIFETIMEBOUND, size_t n) { return split(s, n); }
// expected-error@+2 {{'gs' is released by 'free' and is not an owner [weavec-safe:owner-source]}}
// expected-error@+1 {{'v.items' goes out of scope while it may still own its block [weavec-safe:owner-leak]}}
void b11(const char *WEAVEC_COUNTED_BY(n) s, size_t n) { struct slices v = split(s, n); free(gs); gs = v.items; }
// expected-error@+1 {{'n' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
void b12(struct node *n) { struct node **v = calloc(4, sizeof *v); if (!v) return; v[0] = n; keep = v[0]; free(v); }
// expected-error@+3 {{'n' is borrowed for this call and what reads it by the pointer that is stored here may keep it [weavec-safe:escape]}}
// expected-error@+2 {{'gv' is released by 'free' and is not an owner [weavec-safe:owner-source]}}
// expected-error@+1 {{'v' goes out of scope while it may still own its block [weavec-safe:owner-leak]}}
void b13(struct node *n) { struct node **v = calloc(4, sizeof *v); if (!v) return; v[0] = n; free(gv); gv = v; }
int g13(struct node *n) { struct node **v = calloc(4, sizeof *v); if (!v) return 0; v[0] = n; int r = v[0]->value; free(v); return r; }
// expected-error@+1 {{'n' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
void b14(struct node *n) { struct node **v = calloc(4, sizeof *v); if (!v) return; v[0] = n; struct node **w = v + 1; w[1] = n; keep = w[-1]; free(v); }
// expected-error@+1 {{'n' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
void b15(struct node *n) { struct node **v = calloc(4, sizeof *v); if (!v) return; struct node **w = v; w[0] = n; keep = v[0]; free(v); }
// expected-error@+1 {{'n' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
void b16(struct node *n) { struct node **v = calloc(4, sizeof *v); if (!v) return; v[0] = n; struct node **w = realloc(v, 8 * sizeof *w); if (!w) { free(v); return; } keep = w[0]; free(w); }
// expected-error@+1 {{'a' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
void b17(const int *a, const int *b) { struct pair p = {{a, b}}; ki = p.side[1]; }
int g17(const int *a, const int *b) { struct pair p = {{a, b}}; return *p.side[0] + *p.side[1]; }
// expected-error@+1 {{'a' is borrowed for this call and cannot be returned [weavec-safe:escape]}}
struct pair b18(const int *a, const int *b) { struct pair p = {{a, b}}; return p; }
struct pair g18(const int *a WEAVEC_LIFETIMEBOUND, const int *b WEAVEC_LIFETIMEBOUND) { struct pair p = {{a, b}}; return p; }
// expected-error@+1 {{'n' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
void b19(struct queue *q, struct node *n) { q->items[0] = n; }
void g19(struct queue *q, struct node *WEAVEC_KEPT_BY(q) n) { if (q->cap) q->items[0] = n; }
// expected-error@+1 {{'q' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
void b20(struct queue *q) { keep = q->items[0]; }
// expected-error@+1 {{'q' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
void b21(struct queue *q) { keep = q->items[--q->len]; }
// expected-error@+1 {{'q' is borrowed for this call and cannot be returned [weavec-safe:escape]}}
struct node *b22(struct queue *q) { return q->items[0]; }
struct node *g22(struct queue *q WEAVEC_LIFETIMEBOUND) { return q->items[0]; }
// expected-error@+1 {{'r' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
void b23(struct queue *q, struct queue *r) { q->items[0] = r->items[0]; }
void g23(struct queue *q) { q->items[1] = q->items[0]; }
// expected-error@+3 {{'n' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
// expected-error@+2 {{'c.items' goes out of scope while it may still own its block [weavec-safe:owner-leak]}}
// expected-error@+1 {{'q->items' is left moved when 'b24' returns [weavec-safe:owner-moved]}}
void b24(struct queue *q, struct node *n) { struct queue c = *q; c.items[0] = n; }
// expected-error@+3 {{'q' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
// expected-error@+2 {{'c.items' goes out of scope while it may still own its block [weavec-safe:owner-leak]}}
// expected-error@+1 {{'q->items' is left moved when 'b25' returns [weavec-safe:owner-moved]}}
void b25(struct queue *q) { struct queue c = *q; keep = c.items[0]; }
// expected-error@+1 {{what 'v' owns refers to 'n', which is borrowed for this call, and cannot be stored where it outlives the call [weavec-safe:escape]}}
void b26(struct queue *q, struct node *n) { struct node **v = calloc(4, sizeof *v); if (!v) return; v[0] = n; free(q->items); q->items = v; q->cap = 4; }
void g26(struct queue *q, struct node *WEAVEC_KEPT_BY(q) n) { struct node **v = calloc(4, sizeof *v); if (!v) return; v[0] = n; free(q->items); q->items = v; q->cap = 4; }
// expected-error@+1 {{'n' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
void b27(struct queue *q, struct node *n) { struct queue c = {0}; push(&c, n); free(q->items); *q = c; }
// expected-error@+1 {{'n' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
void b28(struct node *n) { struct queue q = {0}; push(&q, n); struct queue r = q; keep = r.items[0]; free(r.items); }
// expected-error@+1 {{'n' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
void b29(struct node *n) { struct queue q = {0}; push(&q, n); struct node **v = q.items; keep = v[0]; free(v); }
// expected-error@+1 {{'n' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
void b30(struct node *n) { struct queue q = {0}; push(&q, n); for (struct node **p = q.items; p < q.items + q.len; p++) keep = *p; free(q.items); }
// expected-error@+1 {{'n' is borrowed for this call and cannot be passed to 'push', which keeps it in a struct that is not this function's [weavec-safe:escape]}}
void b31(struct node *n) { struct queue q = {0}; push(&q, n); push(&gq, q.items[0]); free(q.items); }
// expected-error@+1 {{'n' is borrowed for this call and cannot be passed to 'push', which keeps it in a struct that is not this function's [weavec-safe:escape]}}
void b32(struct queue *q, struct node *n) { push(q, n); }
void g32(struct queue *q, struct node *WEAVEC_KEPT_BY(q) n) { push(q, n); }
void b33(struct queue *o) { struct node l = {0}; push(o, &l); }
// expected-error@+1 {{'s' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
void b34(struct slices *v, const char *WEAVEC_COUNTED_BY(n) s, size_t n) { if (v->count) v->items[0] = (struct slice){s, n}; }
void g34(struct slices *v, const char *WEAVEC_COUNTED_BY(n) WEAVEC_KEPT_BY(v) s, size_t n) { if (v->count) v->items[0] = (struct slice){s, n}; }
// expected-error@+2 {{'s' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
// expected-error@+1 {{'length' bounds 'text' and is assigned without it [weavec-safe:counted-pair]}}
void b35(struct slices *v, const char *WEAVEC_COUNTED_BY(n) s, size_t n) { if (v->count) { v->items[0].length = 0; v->items[0].text = s; v->items[0].length = n; } }
// expected-error@+3 {{'s' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
// expected-error@+2 {{'gs' is released by 'free' and is not an owner [weavec-safe:owner-source]}}
// expected-error@+1 {{'items' goes out of scope while it may still own its block [weavec-safe:owner-leak]}}
void b36(const char *WEAVEC_COUNTED_BY(n) s, size_t n) { struct slice *items = calloc(1, sizeof *items); if (!items) return; items[0] = (struct slice){s, n}; free(gs); gs = items; }
// expected-error@+2 {{'s' is borrowed for this call and cannot be returned [weavec-safe:escape]}}
// expected-error@+1 {{'items' owns a block and 'b37' does not return an owner [weavec-safe:owner-leak]}}
struct slice *b37(const char *WEAVEC_COUNTED_BY(n) s, size_t n) { struct slice *items = calloc(1, sizeof *items); if (!items) return 0; items[0] = (struct slice){s, n}; return items; }
// expected-error@+1 {{'s' is borrowed for this call and cannot be returned [weavec-safe:escape]}}
struct slices b38(const char *WEAVEC_COUNTED_BY(n) s, size_t n) { struct slice *items = calloc(1, sizeof *items); if (!items) return (struct slices){0}; items[0] = (struct slice){s, n}; return (struct slices){items, 1}; }
struct slices g38(const char *WEAVEC_COUNTED_BY(n) s WEAVEC_LIFETIMEBOUND, size_t n) { struct slice *items = calloc(1, sizeof *items); if (!items) return (struct slices){0}; items[0] = (struct slice){s, n}; return (struct slices){items, 1}; }
// expected-error@+1 {{the address of local 'b' cannot be returned: it is gone when 'b39' returns [weavec-safe:escape]}}
struct slices b39(size_t n) { char b[4] = "abc"; struct slice *items = calloc(1, sizeof *items); if (!items) return (struct slices){0}; items[0] = (struct slice){b, 4}; return (struct slices){items, 1}; }
// expected-error@+1 {{the address of local 'b' cannot be returned: it is gone when 'b40' returns [weavec-safe:escape]}}
struct slices b40(size_t n) { char b[4] = "abc"; return split(b, 4); }
// expected-error@+2 {{'v' holds borrowed pointers (WEAVEC_BORROWED fields), and cannot be returned [weavec-safe:escape]}}
// expected-error@+1 {{'v' points into what 'b' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
struct slices b41(size_t n) { char *b = calloc(4, 1); if (!b) return (struct slices){0}; struct slices v = split(b, 4); free(b); return v; }
// expected-error@+1 {{'v' holds borrowed pointers (WEAVEC_BORROWED fields), and cannot be returned [weavec-safe:escape]}}
struct slices f1(void) { char b[4] = "abc"; struct slice *items = calloc(1, sizeof *items); if (!items) return (struct slices){0}; items[0] = (struct slice){b, 4}; struct slices v = {items, 1}; return v; }
// expected-error@+1 {{'v' holds borrowed pointers (WEAVEC_BORROWED fields), and cannot be returned [weavec-safe:escape]}}
struct slices f2(void) { char b[4] = "abc"; struct slice *items = calloc(1, sizeof *items); if (!items) return (struct slices){0}; items[0] = (struct slice){b, 4}; struct slices v = {0}; v.items = items; v.count = 1; return v; }
// expected-error@+1 {{'v' holds borrowed pointers (WEAVEC_BORROWED fields), and cannot be returned [weavec-safe:escape]}}
struct slices f3(void) { char b[4] = "abc"; struct slices v = {calloc(1, sizeof(struct slice)), 1}; if (!v.items) return (struct slices){0}; v.items[0] = (struct slice){b, 4}; return v; }
// expected-error@+1 {{'v' holds borrowed pointers (WEAVEC_BORROWED fields), and cannot be returned [weavec-safe:escape]}}
struct slices f4(int c) { char b[4] = "abc"; struct slices v = split(b, 4); struct slices w = split("x", 1); if (c) { free(v.items); return w; } free(w.items); return v; }
// expected-error@+1 {{'length' bounds 'text' and is assigned without it [weavec-safe:counted-pair]}}
struct slices f5(void) { char *b = calloc(4, 1); if (!b) return (struct slices){0}; struct slice *items = calloc(1, sizeof *items); if (!items) { free(b); return (struct slices){0}; } items[0].length = 0; items[0].text = b; items[0].length = 4; free(b); return (struct slices){items, 1}; }
struct slices f7(void) { struct slice *items = calloc(1, sizeof *items); if (!items) return (struct slices){0}; items[0] = (struct slice){"abc", 4}; return (struct slices){items, 1}; }
// expected-error@+1 {{'v' holds borrowed pointers (WEAVEC_BORROWED fields), and cannot be stored where it outlives the call [weavec-safe:escape]}}
void f8(struct slices *o) { char b[4] = "abc"; struct slices v = split(b, 4); free(o->items); *o = v; }
// expected-error@+1 {{what 'a' owns refers to 't', which is borrowed for this call, and cannot be returned [weavec-safe:escape]}}
struct nn *WEAVEC_OWNED f9(const char *t) { struct nn *a = calloc(1, sizeof *a), *b = calloc(1, sizeof *b); if (!a || !b) { free(a); free(b); return 0; } *a = (struct nn){.x = b, .t = t}; return a; }
// expected-error@+2 {{'t' is borrowed for this call and cannot be returned [weavec-safe:escape]}}
// expected-error@+1 {{'a' is used after it was moved into '*b' [weavec-safe:owner-moved]}}
struct nn f10(const char *t) { struct nn *a = calloc(1, sizeof *a), *b = calloc(1, sizeof *b); if (!a || !b) { free(a); free(b); return (struct nn){0}; } *b = (struct nn){.x = a, .t = 0}; *a = (struct nn){.x = b, .t = t}; return (struct nn){.x = a}; }
