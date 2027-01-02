// RFC 0069 §4: a function given to a pointer in any way (by `?:`, a cast, a
// table, a statement expression) is compared with the pointer's type.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <weavec.h>
#include <stdlib.h>
#include <string.h>
struct val { char *WEAVEC_OWNED s; };
static int eat(struct val v) { free(v.s); return 0; }
static int show(struct val WEAVEC_BORROWED v) { return v.s != NULL; }
typedef int fshow(struct val WEAVEC_BORROWED);
typedef int feat(struct val);
// expected-error@+1 {{'eat' takes over what its callers own in parameter 1, and the type of the function pointer it is given to says otherwise [weavec-safe:owner-source]}}
fshow *w1(void) { return eat; }
// expected-error@+1 {{'eat' takes over what its callers own in parameter 1, and the type of the function pointer it is given to says otherwise [weavec-safe:owner-source]}}
fshow *w2(int c) { return c ? eat : show; }
// expected-error@+1 {{'eat' takes over what its callers own in parameter 1, and the type of the function pointer it is given to says otherwise [weavec-safe:owner-source]}}
fshow *w3(int c) { return c ? show : eat; }
static void take(fshow *f) { struct val v = {NULL}; f(v); }
// expected-error@+1 {{'eat' takes over what its callers own in parameter 1, and the type of the function pointer it is given to says otherwise [weavec-safe:owner-source]}}
void w4(void) { take(eat); }
// expected-error@+1 {{'eat' takes over what its callers own in parameter 1, and the type of the function pointer it is given to says otherwise [weavec-safe:owner-source]}}
void w5(void) { fshow *a[2] = {show, eat}; take(a[0]); }
// expected-error@+1 {{'eat' takes over what its callers own in parameter 1, and the type of the function pointer it is given to says otherwise [weavec-safe:owner-source]}}
void w6(void) { take((fshow *){eat}); }
// expected-error@+1 {{'eat' takes over what its callers own in parameter 1, and the type of the function pointer it is given to says otherwise [weavec-safe:owner-source]}}
void w7(void) { fshow *f; f = eat; take(f); }
// expected-error@+1 {{'f' takes over what its callers own in parameter 1, and the type of the function pointer it is given to says otherwise [weavec-safe:owner-source]}}
void w8(void) { __typeof__(&eat) f = eat; take(f); }
// expected-error@+1 {{'({ eat; })' takes over what its callers own in parameter 1, and the type of the function pointer it is given to says otherwise [weavec-safe:owner-source]}}
void w9(void) { take(({ eat; })); }
// expected-error@+1 {{'(void)0, eat' takes over what its callers own in parameter 1, and the type of the function pointer it is given to says otherwise [weavec-safe:owner-source]}}
void w10(void) { take(((void)0, eat)); }
struct ops { feat *f; }; struct ops2 { fshow *f; };
static struct ops g = {eat};
// expected-error@+1 {{'g.f' takes over what its callers own in parameter 1, and the type of the function pointer it is given to says otherwise [weavec-safe:owner-source]}}
void w11(void) { struct ops2 o = {g.f}; take(o.f); }
// expected-error@+1 {{'eat' takes over what its callers own in parameter 1, and the type of the function pointer it is given to says otherwise [weavec-safe:owner-source]}}
void w12(void) { take((fshow *)eat); }
// expected-error@+2 {{'*eat' takes over what its callers own in parameter 1, and the type of the function pointer it is given to says otherwise [weavec-safe:owner-source]}}
// expected-error@+1 {{'**&eat' takes over what its callers own in parameter 1, and the type of the function pointer it is given to says otherwise [weavec-safe:owner-source]}}
void w13(void) { take(*eat); take(**&eat); }
static feat *get(void) { return eat; }
// expected-error@+1 {{'get()' takes over what its callers own in parameter 1, and the type of the function pointer it is given to says otherwise [weavec-safe:owner-source]}}
void w14(void) { take(get()); }
// expected-error@+2 {{'show' leaves to its callers what they own in parameter 1, and the type of the function pointer it is given to says otherwise [weavec-safe:owner-source]}}
// expected-error@+1 {{'v.s' is used after it was moved to '1 ? show : eat' [weavec-safe:owner-moved]}}
int w15(void) { struct val v = {strdup("x")}; int r = (1 ? show : eat)(v); free(v.s); return r; }
// expected-error@+2 {{'show' leaves to its callers what they own in parameter 1, and the type of the function pointer it is given to says otherwise [weavec-safe:owner-source]}}
// expected-error@+1 {{'v.s' is used after it was moved to 'c ? eat : show' [weavec-safe:owner-moved]}}
int w16(int c) { struct val v = {strdup("x")}; int r = (c ? eat : show)(v); free(v.s); return r; }
union either { fshow *f; int n; };
// expected-error@+1 {{'eat' takes over what its callers own in parameter 1, and the type of the function pointer it is given to says otherwise [weavec-safe:owner-source]}}
void w17(void) { union either e = {eat}; (void)e; }
// expected-error@+1 {{'eat' takes over what its callers own in parameter 1, and the type of the function pointer it is given to says otherwise [weavec-safe:owner-source]}}
void w18(void) { union either e = {.f = eat}; (void)e; }
// expected-error@+1 {{'eat' takes over what its callers own in parameter 1, and the type of the function pointer it is given to says otherwise [weavec-safe:owner-source]}}
void w19(void) { fshow *f = {eat}; take(f); }
