// RFC 0072 §3: a pointer to pointers that are borrowed goes only to what says
// that it keeps none of them, by each way out of a function; and §2, what a
// function may do with such a pointer that it is given.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include "Inputs/elements-borrowed-calls.h"
static void st(struct node **WEAVEC_COUNTED_BY(n) a, size_t n) { keep = n ? a[0] : NULL; }
static void st1(struct node **a) { keep = *a; }
static void st2(struct node **a) { st1(a); }
static struct node *first(struct node **WEAVEC_COUNTED_BY(n) a, size_t n) { return n ? a[0] : NULL; }
static struct node *first2(struct node **WEAVEC_COUNTED_BY(n) a, size_t n) { struct node **p = a; return n ? *p++ : NULL; }
static int sum(struct node **WEAVEC_COUNTED_BY(n) a, size_t n) { int s = 0; for (size_t i = 0; i < n; i++) s += a[i]->value; return s; }
static void step(struct node **a) { if ((*a)->left) *a = (*a)->left; }
static void set(struct node **a, struct node *b) { *a = b; }
static void copy(struct node **a, struct node **b) { *a = *b; }
static void swap(struct node **a, struct node **b) { struct node *t = *a; *a = *b; *b = t; }
static void put(struct views *v, struct node **WEAVEC_COUNTED_BY(n) a, size_t n) { v->v = a; v->n = n; }
static void useviews(struct views *v) { keep = v->v[0]; }
static void fs(struct node **a) { static struct node *s; s = *a; }
static void fe(struct node *WEAVEC_ESCAPES n) { keep = n; }
static void fe2(struct node **a) { fe(*a); }
static void loc(struct node **a) { struct node *t[2]; t[0] = *a; keep = t[0]; }
static void deep(struct node **a) { struct node **q[1] = {a}; keep = *q[0]; }
// expected-error@+1 {{'x' is borrowed for this call and 'ext' may keep it: the pointers that parameter 'a' points to are not WEAVEC_BORROWED [weavec-safe:escape]}}
void b1(struct node *x) { struct node *a[1] = {x}; ext(a, 1); }
// expected-error@+1 {{'x' is borrowed for this call and 'st' keeps it, or gives it to a function that may: the pointers that parameter 'a' points to are not WEAVEC_BORROWED [weavec-safe:escape]}}
void b2(struct node *x) { struct node *a[1] = {x}; st(a, 1); }
// expected-error@+1 {{'x' is borrowed for this call and 'ext1' may keep it: the pointers that parameter 'a' points to are not WEAVEC_BORROWED [weavec-safe:escape]}}
void b3(struct node *x) { ext1(&x); }
// expected-error@+1 {{'x' is borrowed for this call and 'st1' keeps it, or gives it to a function that may: the pointers that parameter 'a' points to are not WEAVEC_BORROWED [weavec-safe:escape]}}
void b4(struct node *x) { st1(&x); }
void g5(struct node *x) { struct node *a[1] = {x}; extb(a, 1); }
// expected-error@+1 {{'x' is borrowed for this call and 'extr' may keep it: the pointers that parameter 'a' points to are not WEAVEC_BORROWED [weavec-safe:escape]}}
void b6(struct node *x) { struct node *a[1] = {x}; keep = extr(a, 1); }
// expected-error@+1 {{'x' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
void b7(struct node *x) { struct node *a[1] = {x}; keep = first(a, 1); }
// expected-error@+1 {{'x' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
void b8(struct node *x) { struct node *a[1] = {x}; keep = first2(a, 1); }
struct node *g9(struct node *x WEAVEC_LIFETIMEBOUND) { struct node *a[1] = {x}; return first(a, 1); }
int g10(struct node *x, struct node *y) { struct node *a[2] = {x, y}; return sum(a, 2) + first(a, 2)->value; }
int g11(struct node *x) { step(&x); return x->value; }
// expected-error@+1 {{'x' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
void b12(struct node *x) { step(&x); keep = x; }
// expected-error@+1 {{'x' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
void b13(struct node *x) { struct node *t = NULL; set(&t, x); keep = t; }
int g14(struct node *x) { struct node *t = NULL; set(&t, x); return t->value; }
// expected-error@+1 {{'x' is borrowed for this call and 'copy' keeps it, or gives it to a function that may: the pointers that parameter 'b' points to are not WEAVEC_BORROWED [weavec-safe:escape]}}
void b15(struct node *x) { struct node *t = NULL; copy(&t, &x); keep = t; }
// expected-error@+3 {{'x' is borrowed for this call and 'swap' keeps it, or gives it to a function that may: the pointers that parameter 'a' points to are not WEAVEC_BORROWED [weavec-safe:escape]}}
// expected-error@+2 {{'y' is borrowed for this call and 'swap' keeps it, or gives it to a function that may: the pointers that parameter 'b' points to are not WEAVEC_BORROWED [weavec-safe:escape]}}
// expected-error@+1 {{'y' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
void b16(struct node *x, struct node *y) { swap(&x, &y); keep = y; }
// expected-error@+1 {{'x' is borrowed for this call and 'st2' keeps it, or gives it to a function that may: the pointers that parameter 'a' points to are not WEAVEC_BORROWED [weavec-safe:escape]}}
void b17(struct node *x) { st2(&x); }
// expected-error@+1 {{'x' is borrowed for this call and what reads it by the pointer that is stored in 'v' may keep it [weavec-safe:escape]}}
void b18(struct node *x) { struct node *a[1] = {x}; struct views v = {a, 1}; useviews(&v); }
// expected-error@+1 {{'x' is borrowed for this call and 'put' keeps it, or gives it to a function that may: the pointers that parameter 'a' points to are not WEAVEC_BORROWED [weavec-safe:escape]}}
void b19(struct node *x) { struct node *a[1] = {x}; struct views v = {0}; put(&v, a, 1); useviews(&v); }
// expected-error@+1 {{'x' is borrowed for this call and 'fs' keeps it, or gives it to a function that may: the pointers that parameter 'a' points to are not WEAVEC_BORROWED [weavec-safe:escape]}}
void b20(struct node *x) { fs(&x); }
// expected-error@+1 {{'x' is borrowed for this call and 'fe2' keeps it, or gives it to a function that may: the pointers that parameter 'a' points to are not WEAVEC_BORROWED [weavec-safe:escape]}}
void b21(struct node *x) { fe2(&x); }
// expected-error@+1 {{'x' is borrowed for this call and 'loc' keeps it, or gives it to a function that may: the pointers that parameter 'a' points to are not WEAVEC_BORROWED [weavec-safe:escape]}}
void b22(struct node *x) { loc(&x); }
// expected-error@+1 {{'x' is borrowed for this call and 'extv' may keep it: the pointers that parameter 'p' points to are not WEAVEC_BORROWED [weavec-safe:escape]}}
void b23(struct node *x) { extv(&x); }
// expected-error@+1 {{'x' is borrowed for this call and 'ext3' may keep it: the pointers that parameter 'a' points to are not WEAVEC_BORROWED [weavec-safe:escape]}}
void b24(struct node *x) { struct node **p = &x; ext3(&p); }
// expected-error@+1 {{'x' is borrowed for this call and 'ext3b' may keep it: the pointers that parameter 'a' points to are not WEAVEC_BORROWED [weavec-safe:escape]}}
void b25(struct node *x) { struct node **p = &x; ext3b(&p); }
void g26(struct node *x) { struct node **p = &x; ext3c(&p); }
// expected-error@+1 {{'x' is borrowed for this call and 'deep' keeps it, or gives it to a function that may: the pointers that parameter 'a' points to are not WEAVEC_BORROWED [weavec-safe:escape]}}
void b27(struct node *x) { deep(&x); }
// expected-error@+1 {{'x' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
void b28(struct node *x) { struct node *t = extl((struct node *[]){x}, 1); keep = t; }
// expected-error@+1 {{'x' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
void b29(struct node *x) { struct node **p = &x; keep = *p; }
// expected-error@+1 {{'x' is borrowed for this call and 'ext1' may keep it: the pointers that parameter 'a' points to are not WEAVEC_BORROWED [weavec-safe:escape]}}
void b30(struct node *x, struct node *y, int c) { struct node **p = &x; if (c) p = &y; ext1(p); }
// expected-error@+1 {{'x' is borrowed for this call and the function may keep it: the pointers that parameter 1 points to are not WEAVEC_BORROWED [weavec-safe:escape]}}
void b31(struct node *x) { void (*f)(struct node **) = st1; f(&x); }
// expected-error@+1 {{'st1' does not say that it only borrows the pointers that parameter 1 points to, and the type of the function pointer it is given to says otherwise [weavec-safe:escape]}}
void b32(struct node *x) { void (*f)(struct node *WEAVEC_BORROWED *) = st1; f(&x); }
void g33(struct node *WEAVEC_ESCAPES x) { struct node *a[1] = {x}; ext(a, 1); st(a, 1); ext1(&x); }
void g34(struct node *x) { struct node *a[1] = {x->left}; ext(a, 1); }
// expected-error@+1 {{'a' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
void ann1(struct node *WEAVEC_BORROWED *a) { keep = *a; }
// expected-error@+1 {{'a' is borrowed for this call and 'ext1' may keep it: the pointers that parameter 'a' points to are not WEAVEC_BORROWED [weavec-safe:escape]}}
void ann2(struct node *WEAVEC_BORROWED *a) { ext1(a); }
void ann3(struct node *WEAVEC_BORROWED *a) { extb(a, 1); step(a); }
// expected-error@+1 {{'b' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
void ann4(struct node *WEAVEC_BORROWED *a, struct node *b) { *a = b; }
void ann5(struct node *WEAVEC_BORROWED *a, struct node *WEAVEC_KEPT_BY(a) b) { *a = b; }
// expected-error@+1 {{'a' is borrowed for this call and cannot be returned [weavec-safe:escape]}}
struct node *ann6(struct node *WEAVEC_BORROWED *a) { return *a; }
struct node *ann7(struct node *WEAVEC_BORROWED *a WEAVEC_LIFETIMEBOUND) { return *a; }
// expected-error@+1 {{'a' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
void ann8(struct node *WEAVEC_BORROWED *a) { struct node *n = *a; while (n->left) n = n->left; keep = n; }
// expected-error@+1 {{'a' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
void ann9(struct node *WEAVEC_BORROWED *a) { struct node *n = *a; struct node *m = n; keep = m; }
// expected-error@+1 {{'b' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
void ann10(struct node *WEAVEC_BORROWED *a, struct node *WEAVEC_BORROWED *b) { *a = *b; }
// expected-error@+1 {{'x' is borrowed for this call and cannot be passed to 'ann5', which keeps it where it outlives this call [weavec-safe:escape]}}
void b35(struct node *x, struct node *WEAVEC_BORROWED *a) { ann5(a, x); }
int g36(struct node *x) { struct node *p = NULL; ann5(&p, x); return p->value; }
// expected-error@+1 {{'x' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
void b37(struct node *x) { struct node *p = NULL; ann5(&p, x); keep = p; }
// expected-error@+1 {{'x' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
void b38(struct node *x) { struct node *p[2] = {0}; ann5(&p[1], x); keep = p[1]; }
int g39(const char *s) { const char *p = s; char *e; long v = strtol(p, &e, 10); return v + *e; }
// expected-error@+1 {{'a' is borrowed for this call and what reads it by the pointer that is returned may keep it [weavec-safe:escape]}}
const char *by1(const char *WEAVEC_BORROWED *a WEAVEC_LIFETIMEBOUND) { return (const char *)a; }
const char *by2(const char *WEAVEC_BORROWED *a WEAVEC_LIFETIMEBOUND) { const char *s = *a; while (*s == ' ') s++; return s; }
static const char *pick(const char *const *WEAVEC_COUNTED_BY(n) names, size_t n, const char *other) { for (size_t i = 0; i < n; i++) if (names[i][0] == 'x') return names[i]; return other; }
const char *kc;
// expected-error@+1 {{'x' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
void b50(const char *x) { const char *a[2] = {x, "b"}; kc = pick(a, 2, "z"); }
int g51(const char *x) { const char *a[2] = {x, "b"}; return *pick(a, 2, x); }
struct node **ret1(struct node **a WEAVEC_LIFETIMEBOUND) { return a; }
// expected-error@+2 {{'x' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
// expected-error@+1 {{'x' is borrowed for this call and 'ret1' may keep it: the pointers that parameter 'a' points to are not WEAVEC_BORROWED [weavec-safe:escape]}}
void b52(struct node *x) { keep = *ret1(&x); }
// expected-error@+2 {{'x' is borrowed for this call and 'ret1' may keep it: the pointers that parameter 'a' points to are not WEAVEC_BORROWED [weavec-safe:escape]}}
// expected-error@+1 {{'x' is borrowed for this call and 'ext1' may keep it: the pointers that parameter 'a' points to are not WEAVEC_BORROWED [weavec-safe:escape]}}
void b53(struct node *x) { struct node **p = ret1(&x); ext1(p); }
struct views retv(struct node **a WEAVEC_LIFETIMEBOUND) { return (struct views){a, 1}; }
// expected-error@+1 {{'x' is borrowed for this call and 'retv' keeps it, or gives it to a function that may: the pointers that parameter 'a' points to are not WEAVEC_BORROWED [weavec-safe:escape]}}
void b54(struct node *x) { struct views v = retv(&x); keep = v.v[0]; }
struct views2 retv2(struct node *WEAVEC_BORROWED *a WEAVEC_LIFETIMEBOUND) { return (struct views2){a, 1}; }
// expected-error@+1 {{'v' holds borrowed pointers (WEAVEC_BORROWED fields), and cannot be stored where it outlives the call [weavec-safe:escape]}}
void b55(struct node *x) { struct views2 v = retv2(&x); keep = v.v[0]; }
int g55(struct node *x) { struct views2 v = retv2(&x); return v.v[0]->value; }
// expected-error@+1 {{'v' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
void useviews2(struct views2 *v) { keep = v->v[0]; }
// expected-error@+1 {{'v' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
void useviews3(struct views2 v) { keep = v.v[0]; }
int useviews4(struct views2 v) { return v.v[0]->value; }
