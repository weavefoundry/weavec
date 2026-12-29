// RFC 0043 amendment 226: what a record owns, and then the record, released
// or moved out of a table that holds it, or its pointer: the members are gone
// with it, if nothing can name the record by another place in between.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
typedef struct M3 { char *WEAVEC_OWNED a; char *WEAVEC_OWNED b; } M3;
typedef struct T { M3 *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) at; int n, cap; M3 *WEAVEC_OWNED one; } T;
typedef struct Val { M3 *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) at; int n, cap; } Val;
void look(const M3 *m);
void any(void);
void lookt(T *t);
void rel(char *WEAVEC_OWNED s);
// (A record of a table goes, and the last takes its place.)
void a1(T *d, int i) { M3 *r = d->at[i]; free(r->a); free(r->b); free(r); d->at[i] = d->at[--d->n]; d->at[d->n] = NULL; }
void a2(T *d, int i) { M3 *r = d->at[i]; free(r->a); free(r->b); free(r); d->n--; d->at[i] = d->at[d->n]; d->at[d->n] = NULL; }
void a3(T *d, int i) { M3 *r = d->at[i]; d->at[i] = d->at[--d->n]; d->at[d->n] = NULL; free(r->a); free(r->b); free(r); }
void a4(T *d, int i) { M3 *r = d->at[i]; rel(r->a); rel(r->b); free(r); d->at[i] = d->at[--d->n]; d->at[d->n] = NULL; }
// (What it owns goes elsewhere first.)
void a5(T *t, int i, M3 *to) { M3 *k = t->at[i]; if (!k) return; free(to->a); free(to->b); *to = *k; free(k); t->at[i] = NULL; }
M3 a6(T *t, int i) { M3 *k = t->at[i]; if (!k) return (M3){0}; M3 r = *k; free(k); t->at[i] = NULL; return r; }
void a7(T *t, int i, M3 *to) { M3 *k = t->at[i]; if (!k) return; M3 r = *k; free(k); t->at[i] = NULL; free(r.a); free(r.b); }
void a8(T *t, int i, M3 *to) { M3 *k = t->at[i]; if (!k) return; free(to->b); to->b = k->b; free(k->a); free(k); t->at[i] = NULL; }
void a9(T *t, int i, M3 *to) { M3 *k = t->at[i]; if (!k) return; free(to->b); free(to->a); to->b = k->b; to->a = k->a; free(k); t->at[i] = NULL; }
// (Records that are elements themselves.)
void a10(Val *d, int i) { M3 *r = &d->at[i]; free(r->a); free(r->b); memmove(&d->at[i], &d->at[i + 1], (size_t)(d->n - i - 1) * sizeof d->at[0]); memset(&d->at[--d->n], 0, sizeof d->at[0]); }
void a11(Val *d, int i) { free(d->at[i].a); free(d->at[i].b); memmove(&d->at[i], &d->at[i + 1], (size_t)(d->n - i - 1) * sizeof d->at[0]); memset(&d->at[--d->n], 0, sizeof d->at[0]); }
void a12(Val *d, int i) { free(d->at[i].a); free(d->at[i].b); d->at[i] = d->at[--d->n]; d->at[d->n] = (M3){0}; }
void a13(Val *d, int i) { rel(d->at[i].a); rel(d->at[i].b); d->at[i] = d->at[--d->n]; d->at[d->n] = (M3){0}; }
void a14(Val *d, int i) { M3 *r = &d->at[i]; free(r->a); free(r->b); *r = d->at[--d->n]; d->at[d->n] = (M3){0}; }
void a15(Val *d, int i) { M3 *r = &d->at[i]; rel(r->a); rel(r->b); *r = d->at[--d->n]; d->at[d->n] = (M3){0}; }
void a16(Val *d, int i) { M3 *r = &d->at[i]; free(r->a); free(r->b); r->a = r->b = NULL; }
void a17(Val *d, int i) { M3 *r = &d->at[i]; free(r->a); free(r->b); *r = (M3){0}; }
void a18(Val *d, int i) { M3 *r = &d->at[i]; free(r->a); free(r->b); memset(r, 0, sizeof *r); }
void a19(Val *d, int i) { M3 *r = &d->at[i]; rel(r->a); rel(r->b); memset(r, 0, sizeof *r); }
void a20(Val *d, int i) { free(d->at[i].a); free(d->at[i].b); for (int j = i; j < d->n - 1; j++) d->at[j] = d->at[j + 1]; d->at[--d->n] = (M3){0}; }
void a21(Val *d, int i) { free(d->at[i].a); free(d->at[i].b); d->n--; memmove(d->at + i, d->at + i + 1, (size_t)(d->n - i) * sizeof *d->at); d->at[d->n] = (M3){0}; }
// (Releases that are tested.)
void a22(T *t) { for (int i = 0; i < t->n; i++) { M3 *k = t->at[i]; if (k) { free(k->a); free(k->b); } free(k); } free(t->at); t->at = NULL; t->n = 0; }
void a23(T *t, int i) { M3 *k = t->at[i]; if (!k) return; if (k->a) free(k->a); if (k->b) free(k->b); free(k); t->at[i] = NULL; }
void a24(T *t, int i) { M3 *k = t->at[i]; if (k) { if (k->a) free(k->a); if (k->b) free(k->b); free(k); t->at[i] = NULL; } }
void a25(T *t, int i) { M3 *k = t->at[i]; if (k) { free(k->a); free(k->b); } free(k); t->at[i] = NULL; }
void a26(T *t) { M3 *k = t->one; if (k) { free(k->a); free(k->b); } free(k); t->one = NULL; }
void a27(T *t) { if (t->one) { free(t->one->a); free(t->one->b); } free(t->one); t->one = NULL; }
void a28(T *t, int i) { if (t->at[i]) { free(t->at[i]->a); free(t->at[i]->b); } free(t->at[i]); t->at[i] = NULL; }
void a29(T *t, int i) { if (t->at[i]) { if (t->at[i]->a) free(t->at[i]->a); if (t->at[i]->b != NULL) free(t->at[i]->b); free(t->at[i]); t->at[i] = NULL; } }
void a30(T *t, int i) { if (t->at[i]->a) { free(t->at[i]->a); } if (t->at[i]->b) { free(t->at[i]->b); } if (t->at[i]) free(t->at[i]); t->at[i] = NULL; }
// (All of them, and then the array.)
void a31(T *t) { for (int i = 0; i < t->n; i++) if (t->at[i]) { free(t->at[i]->a); free(t->at[i]->b); free(t->at[i]); } free(t->at); t->at = NULL; t->n = 0; }
void a32(T *t) { for (int i = 0; i < t->n; i++) { if (!t->at[i]) continue; free(t->at[i]->a); free(t->at[i]->b); free(t->at[i]); } free(t->at); t->at = NULL; t->n = 0; }
void a33(T *t) { for (int i = 0; i < t->n; i++) { free(t->at[i]->a); free(t->at[i]->b); free(t->at[i]); } free(t->at); t->at = NULL; t->n = 0; }
void a34(T *t) { for (int i = 0; i < t->n; i++) if (t->at[i]) { free(t->at[i]); } free(t->at); t->at = NULL; t->n = 0; }
void a35(T *t) { for (int i = 0; i < t->n; i++) if (t->at[i] != NULL) free(t->at[i]); free(t->at); t->at = NULL; t->n = 0; }
void a36(void) { T t = {0}; t.at = calloc(4, sizeof *t.at); if (!t.at) return; t.n = 4; for (int i = 0; i < t.n; i++) if (t.at[i]) { free(t.at[i]->a); free(t.at[i]->b); free(t.at[i]); } free(t.at); }
void a38(T *t) { for (int i = 0; i < t->n; i++) { M3 *k = t->at[i]; if (k) { free(k->a); free(k->b); free(k); } } free(t->at); t->at = NULL; t->n = 0; }
void a39(T *t) { for (int i = 0; i < t->n; i++) { if (t->at[i] == NULL) continue; free(t->at[i]->a); free(t->at[i]->b); free(t->at[i]); } free(t->at); t->at = NULL; t->n = 0; }
void a40(T *t) { int i = 0; while (i < t->n) { if (t->at[i]) { free(t->at[i]->a); free(t->at[i]->b); free(t->at[i]); } i++; } free(t->at); t->at = NULL; t->n = 0; }
void a41(T *t) { for (int i = 0; i < t->n; i++) { if (t->at[i]) free(t->at[i]); if (i == 3) break; } free(t->at); t->at = NULL; t->n = 0; }
void a42(T *t) { for (int i = 0; i < t->n; i++) if (t->at[i] && t->at[i]->a) { free(t->at[i]->a); free(t->at[i]->b); free(t->at[i]); } else free(t->at[i]); free(t->at); t->at = NULL; }
void a43(T *t) { for (int i = t->n - 1; i >= 0; --i) if (t->at[i]) { if (t->at[i]->a) free(t->at[i]->a); if (t->at[i]->b) free(t->at[i]->b); free(t->at[i]); } free(t->at); t->at = NULL; }
// (What runs in between names no record.)
void a44(T *t, int i, int j) { M3 *k = t->at[i]; if (!k) return; free(k->a); any(); free(k->b); free(k); t->at[i] = NULL; }
void a45(T *t, int i, int j) { M3 *k = t->at[i]; if (!k) return; free(k->a); printf("gone\n"); free(k->b); free(k); t->at[i] = NULL; }
void a46(T *t, int i, int j) { M3 *k = t->at[i]; if (!k) return; free(k->a); t->n--; free(k->b); free(k); t->at[i] = NULL; }
// (Another index may name the same record.)
// expected-error@+1 {{the owners in '*k' are moved out and it still holds them [weavec-safe:owner-slot]}}
void b47(T *t, int i, M3 *to) { M3 *k = t->at[i]; if (!k) return; free(to->a); free(to->b); *to = *k; look(t->at[i]); free(k); t->at[i] = NULL; }
// expected-error@+1 {{'k->a' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
void b48(T *t, int i, int j) { M3 *k = t->at[i]; if (!k) return; free(k->a); M3 *q = t->at[j]; if (q) look(q); free(k->b); free(k); t->at[i] = NULL; }
// expected-error@+1 {{'k->a' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
void b49(T *t, int i) { M3 *k = t->at[i]; if (!k) return; free(k->a); look(t->at[i]); free(k->b); free(k); t->at[i] = NULL; }
// expected-error@+1 {{'k->a' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
void b50(T *t, int i, int j) { M3 *k = t->at[i]; if (!k) return; free(k->a); M3 *q = t->at[j]; if (q && q->a) printf("%s\n", q->a); free(k->b); free(k); t->at[i] = NULL; }
// expected-error@+1 {{'k->a' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
void b51(T *t, int i, int j) { M3 *k = t->at[i]; if (!k) return; free(k->a); if (t->at[j]->a) printf("%s\n", t->at[j]->a); free(k->b); free(k); t->at[i] = NULL; }
// expected-error@+1 {{the owners in '*k' are moved out and it still holds them [weavec-safe:owner-slot]}}
void b52(T *t, int i, int j, M3 *to) { M3 *k = t->at[i]; if (!k) return; free(to->a); free(to->b); *to = *k; if (t->at[j]->a) printf("%s\n", t->at[j]->a); free(k); t->at[i] = NULL; }
// expected-error@+2 {{'k->a' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
// expected-error@+1 {{'k->a' may still own its block when 'k' is released [weavec-safe:owner-leak]}}
void b53(T *t, int i, int j) { M3 *k = t->at[i]; if (!k) return; free(k->a); free(t->at[j]->a); t->at[j]->a = NULL; free(k->b); free(k); t->at[i] = NULL; }
// expected-error@+2 {{'t->at[i]->a' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
// expected-error@+1 {{'t->at[j]->a' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
void b54(T *t, int i, int j) { free(t->at[i]->a); free(t->at[j]->a); free(t->at[i]->b); free(t->at[i]); t->at[i] = NULL; t->at[j]->a = NULL; }
// expected-error@+1 {{'t->at[i]->a' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
void b55(T *t, int i, int j) { free(t->at[i]->a); free(t->at[j]->b); t->at[j]->b = NULL; free(t->at[i]->b); free(t->at[i]); t->at[i] = NULL; }
// expected-error@+1 {{'t->one->a' is used after it was released by 'free' [weavec-safe:owner-moved]}}
void b56(T *t) { M3 *k = t->one; if (!k) return; free(k->a); if (t->one->a) printf("%s\n", t->one->a); free(k->b); free(k); t->one = NULL; }
// expected-error@+2 {{'k->a' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
// expected-error@+1 {{the owners in '*t->at[j]' are moved out and it still holds them [weavec-safe:owner-slot]}}
void b57(T *t, int i, int j) { M3 *k = t->at[i]; if (!k) return; free(k->a); M3 c = *t->at[j]; free(k->b); free(k); t->at[i] = NULL; t->at[j] = NULL; free(c.a); free(c.b); }
// (The record that was copied is read, or stays.)
// expected-error@+1 {{the owners in '*k' are moved out and it still holds them [weavec-safe:owner-slot]}}
void b58(T *t, int i, M3 *to) { M3 *k = t->at[i]; if (!k) return; free(to->a); free(to->b); *to = *k; look(k); free(k); t->at[i] = NULL; }
// expected-error@+1 {{the owners in '*k' are moved out and it still holds them [weavec-safe:owner-slot]}}
void b59(T *t, int i, M3 *to) { M3 *k = t->at[i]; if (!k) return; free(to->a); free(to->b); *to = *k; look(t->at[i]); free(k); t->at[i] = NULL; }
// expected-error@+3 {{the owners in '*k' are moved out and it still holds them [weavec-safe:owner-slot]}}
// expected-error@+2 {{'k' was taken from 't' before the call to 'lookt', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
// expected-error@+1 {{'k' is given up while 't->at[i]' still owns its block [weavec-safe:owner-moved]}}
void b60(T *t, int i, M3 *to) { M3 *k = t->at[i]; if (!k) return; free(to->a); free(to->b); *to = *k; lookt(t); free(k); t->at[i] = NULL; }
// expected-error@+1 {{the owners in '*k' are moved out and it still holds them [weavec-safe:owner-slot]}}
void b61(T *t, int i, M3 *to) { M3 *k = t->at[i]; if (!k) return; free(to->a); free(to->b); *to = *k; free(k->a); free(k); t->at[i] = NULL; }
// expected-error@+1 {{the owners in '*k' are moved out and it still holds them [weavec-safe:owner-slot]}}
void b62(T *t, int i, M3 *to) { M3 *k = t->at[i]; if (!k) return; free(to->a); free(to->b); *to = *k; }
// expected-error@+1 {{the owners in '*k' are moved out and it still holds them [weavec-safe:owner-slot]}}
void b63(T *t, int i, M3 *to, int c) { M3 *k = t->at[i]; if (!k) return; free(to->a); free(to->b); *to = *k; if (c) return; free(k); t->at[i] = NULL; }
// (Not on every path, or twice.)
// expected-error@+2 {{'t->at[i]->a' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
// expected-error@+1 {{'t->at[i]->b' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
void b64(T *t, int i, int c) { if (t->at[i]) { free(t->at[i]->a); free(t->at[i]->b); } if (c) free(t->at[i]); t->at[i] = NULL; }
// expected-error@+1 {{'t->at[i]->a' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
void b65(T *t, int i, int c) { if (t->at[i]) { free(t->at[i]->a); if (c) return; free(t->at[i]->b); } free(t->at[i]); t->at[i] = NULL; }
// expected-error@+2 {{'t->at[i]->a' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
// expected-error@+1 {{'t->at[i]->b' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
void b66(T *t, int i, int c) { if (t->at[i]) { free(t->at[i]->a); free(t->at[i]->b); } if (t->at[i]->a) c++; free(t->at[i]); t->at[i] = NULL; }
// expected-error@+1 {{'t->at[i]->a' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
void b67(T *t, int i, int c) { while (c--) { free(t->at[i]->a); } free(t->at[i]); t->at[i] = NULL; }
// expected-error@+2 {{'k->a' may still own its block when 'k' is released [weavec-safe:owner-leak]}}
// expected-error@+1 {{'k->a' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
void b68(T *t, int i, int c) { M3 *k = t->at[i]; if (!k) return; while (c--) { free(k->a); } free(k->b); free(k); t->at[i] = NULL; }
// expected-error@+2 {{'k->a' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
// expected-error@+1 {{'k->b' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
void b69(T *t, int i, int c) { M3 *k = t->at[i]; if (k) { free(k->a); free(k->b); } if (c) return; free(k); t->at[i] = NULL; }
// expected-error@+2 {{'k->a' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
// expected-error@+1 {{'k->b' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
void b70(T *t, int i, int c) { M3 *k = t->at[i]; if (k) { free(k->a); free(k->b); } if (k && k->a) c++; free(k); t->at[i] = NULL; }
// expected-error@+1 {{'k->b' may still own its block when 'k' is released [weavec-safe:owner-leak]}}
void b71(T *t, int i) { M3 *k = t->at[i]; if (k) { free(k->a); } free(k); t->at[i] = NULL; }
// expected-error@+1 {{'k' is given up while 't->at[0]' still owns its block [weavec-safe:owner-moved]}}
void b72(T *t, int i, int c) { M3 *k = t->at[i]; if (k) { free(k->a); free(k->b); } else { k = t->at[0]; } free(k); t->at[i] = NULL; }
// expected-error@+2 {{'k->a' may still own its block when 'k' is released [weavec-safe:owner-leak]}}
// expected-error@+1 {{'k->b' may still own its block when 'k' is released [weavec-safe:owner-leak]}}
void b73(T *t, int i, int c) { M3 *k = t->at[i]; if (k) { if (c) { free(k->a); free(k->b); } } free(k); t->at[i] = NULL; }
// expected-error@+2 {{'k->a' may still own its block when 'k' is released [weavec-safe:owner-leak]}}
// expected-error@+1 {{'k->b' may still own its block when 'k' is released [weavec-safe:owner-leak]}}
void b74(T *t, int i, int c) { M3 *k = t->at[i]; if (k && c) { free(k->a); free(k->b); } free(k); t->at[i] = NULL; }
// (A turn may be run again, or name another element.)
// expected-error@+1 {{'t->at[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
void b75(T *t) { int i = 0; while (i < t->n) { if (t->at[i]) free(t->at[i]); if (t->n > 7) i++; } free(t->at); t->at = NULL; t->n = 0; }
// expected-error@+1 {{'t->at[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
void b76(T *t) { int i = 0; while (i < t->n) { if (t->at[i]) free(t->at[i]); if (t->n > 7) continue; i++; } free(t->at); t->at = NULL; t->n = 0; }
// expected-error@+1 {{'t->at[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
void b77(T *t) { for (int i = 0; i < t->n; i++) { if (t->at[i]) free(t->at[i]); if (t->at[i]) free(t->at[i]); } free(t->at); t->at = NULL; t->n = 0; }
// expected-error@+2 {{'t->at[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
// expected-error@+1 {{'t->at[0]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
void b78(T *t) { for (int i = 0; i < t->n; i++) { if (t->at[i]) free(t->at[i]); if (t->at[0]) free(t->at[0]); } free(t->at); t->at = NULL; t->n = 0; }
// expected-error@+1 {{'t->at[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
void b79(T *t) { for (int i = 0; i < t->n; i++) { if (t->at[i]) free(t->at[i]); if (i == 3) return; } free(t->at); t->at = NULL; t->n = 0; }
// expected-error@+1 {{'t->at[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
void b80(T *t) { for (int i = 0; i < t->n; i++) { if (t->at[i]) free(t->at[i]); if (i == 3) { i--; continue; } } free(t->at); t->at = NULL; t->n = 0; }
// expected-error@+1 {{'t->at[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
void b81(T *t) { for (int i = 0; i < t->n; i++) { if (t->at[i]) free(t->at[i]); if (i-- == 3) continue; } free(t->at); t->at = NULL; t->n = 0; }
// expected-error@+2 {{'t->at[0]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
// expected-error@+1 {{'t->at[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
void b82(T *t) { for (int i = 0; i < t->n; i++) if (t->at[i]) free(t->at[i]); else free(t->at[0]); free(t->at); t->at = NULL; }
