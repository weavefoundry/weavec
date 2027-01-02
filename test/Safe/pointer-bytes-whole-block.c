// RFC 0054 amendment 46: a block of a size that the program computes is filled
// with 0 whole, and a `void *` between two others in a `?:` is converted back.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
struct obj { int type; struct obj *next; };
void *user;
struct obj *WEAVEC_OWNED ok1(size_t size) { struct obj *o = malloc(size); if (!o) return NULL; memset(o, 0, size); return o; }
// expected-error@+1 {{writing 'struct obj' as bytes could forge the pointers it holds [weavec-safe:pointer-bytes]}}
struct obj *WEAVEC_OWNED bad1(size_t size) { struct obj *o = malloc(size); if (!o) return NULL; size--; memset(o, 0, size); return o; }
// expected-error@+1 {{writing 'struct obj' as bytes could forge the pointers it holds [weavec-safe:pointer-bytes]}}
struct obj *WEAVEC_OWNED bad2(size_t size, size_t n) { struct obj *o = malloc(size); if (!o) return NULL; memset(o, 0, n); return o; }
// expected-error@+1 {{writing 'struct obj' as bytes could forge the pointers it holds [weavec-safe:pointer-bytes]}}
struct obj *WEAVEC_OWNED bad3(size_t size, struct obj *other) { struct obj *o = malloc(size); if (!o) return NULL; memset(other, 0, size); return o; }
// expected-error@+1 {{writing 'struct obj' as bytes could forge the pointers it holds [weavec-safe:pointer-bytes]}}
struct obj *WEAVEC_OWNED bad4(size_t size) { struct obj *o = malloc(size); if (!o) return NULL; memset(o, 1, size); return o; }
// expected-error@+1 {{writing 'struct obj' as bytes could forge the pointers it holds [weavec-safe:pointer-bytes]}}
struct obj *WEAVEC_OWNED bad5(int size) { struct obj *o = malloc(size); if (!o) return NULL; memset(o, 0, size); return o; }
void ok6(void) { FILE *out = user ? user : stdout; fputs("x", out); }
// expected-error@+1 {{writing 'FILE' as bytes could forge the pointers it holds [weavec-safe:pointer-bytes]}}
void bad7(FILE *f) { char *p = user ? (void *)f : user; if (p) p[0] = 1; }
// expected-error@+1 {{writing 'FILE' as bytes could forge the pointers it holds [weavec-safe:pointer-bytes]}}
void bad8(FILE *f) { unsigned char *p = (unsigned char *)(user ? (void *)f : user); if (p) p[0] = 1; }
struct a { struct obj *p; }; struct b { long l; };
void q9(struct a *a) { struct b *b = user ? user : (void *)a; b->l = 1; }
// expected-error@+1 {{writing 'struct a' as bytes could forge the pointers it holds [weavec-safe:pointer-bytes]}}
void bad10(struct a *a) { const char *b = user ? user : (void *)a; if (b[0]) puts("x"); }
