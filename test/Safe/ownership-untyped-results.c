// RFC 0043 amendment 196: a `void *` that a function of another file returns is
// of the type that the program converts it to, and one that is given only
// numbers makes a new block: a wrapper of `realloc` or `malloc` ends no borrow
// of what it cannot release.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <weavec.h>
#include <stdlib.h>
struct inner { int v; };
struct function { int *WEAVEC_OWNED WEAVEC_COUNTED_BY(room) ops; size_t room, count; struct inner *WEAVEC_OWNED in; };
struct parser { struct function *WEAVEC_OWNED fs; };
void *WEAVEC_OWNED grow(void *WEAVEC_OWNED block, size_t size);
void *WEAVEC_OWNED xmalloc(size_t size);
void *WEAVEC_OWNED take(struct parser *p);
static void a(struct parser *p) { int *ops = grow(p->fs->ops, 8); p->fs->ops = ops; p->fs->room = 2; }
static void b(struct parser *p) { struct function *f = grow(p->fs, sizeof *f); p->fs = f; }
static void c(struct parser *p) { struct inner *f = xmalloc(sizeof *f); f->v = 1; free(p->fs->in); p->fs->in = f; }
static void d(struct parser *p) { struct inner *f = take(p); free(f); }
static void e(struct parser *p) { free(take(p)); }
static void g(struct parser *p) { int *ops = xmalloc(8); free(p->fs->ops); p->fs->ops = ops; p->fs->room = 2; }
void ok1(struct parser *p) { struct function *fs = p->fs; a(p); fs->count = 0; }
// expected-error@+1 {{'fs' was taken from 'p' before the call to 'b', which may release or replace what 'p' owns [weavec-safe:stale-borrow]}}
void bad2(struct parser *p) { struct function *fs = p->fs; b(p); fs->count = 0; }
void ok3(struct parser *p) { struct function *fs = p->fs; c(p); fs->count = 0; }
// expected-error@+1 {{'i' was taken from 'p' before the call to 'c', which may release or replace what 'p' owns [weavec-safe:stale-borrow]}}
void bad3(struct parser *p) { struct inner *i = p->fs->in; c(p); i->v = 0; }
// expected-error@+1 {{'fs' was taken from 'p' before the call to 'd', which may release or replace what 'p' owns [weavec-safe:stale-borrow]}}
void bad4(struct parser *p) { struct function *fs = p->fs; d(p); fs->count = 0; }
// expected-error@+1 {{'fs' was taken from 'p' before the call to 'e', which may release or replace what 'p' owns [weavec-safe:stale-borrow]}}
void bad5(struct parser *p) { struct function *fs = p->fs; e(p); fs->count = 0; }
void ok6(struct parser *p) { struct function *fs = p->fs; g(p); fs->count = 0; }
// expected-error@+1 {{'o' was taken from 'p' before the call to 'g', which may release or replace what 'p' owns [weavec-safe:stale-borrow]}}
void bad6(struct parser *p) { int *o = p->fs->ops; g(p); o[0] = 0; }
// expected-error@+1 {{'o' was taken from 'p' before the call to 'a', which may release or replace what 'p' owns [weavec-safe:stale-borrow]}}
void bad7(struct parser *p) { int *o = p->fs->ops; a(p); o[0] = 0; }
