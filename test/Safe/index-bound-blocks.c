// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// (RFC 0041 amendment 48.)
// RUN: %weavec_cc -fno-builtin -std=gnu17 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0071 §2, §3: the first and the last turn of a loop, blocks that a function
// allocated, and calls that always use more than there is.
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <weavec.h>
struct buf { char *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) data; size_t len, cap; };
int w1(int *WEAVEC_COUNTED_BY(n) a, int n) { int i = 0, s = 0; while (i <= n) { s += a[i]; i++; } return s; } // expected-error {{'a[i]' is out of bounds in the last turn of its loop, which goes on while 'i <= n': 'a' has 'n' elements [weavec-safe:index-bound]}}
int w2(int *WEAVEC_COUNTED_BY(n) a, int n) { int s = 0; for (int i = n; i >= 0; i--) s += a[i]; return s; } // expected-error {{'a[i]' is out of bounds in the first turn of its loop, where 'i' is 'n': 'a' has 'n' elements [weavec-safe:index-bound]}}
int w3(int *WEAVEC_COUNTED_BY(n) a, int n) { int s = 0; for (int i = n - 1; i >= 0; i--) s += a[i]; return s; }
char *WEAVEC_OWNED w6(const char *WEAVEC_COUNTED_BY(n) s, size_t n) { char *p = malloc(n); if (!p) return NULL; memcpy(p, s, n); p[n] = 0; return p; } // expected-error {{'p[n]' is always out of bounds: 'p' has 'n' elements [weavec-safe:index-bound]}}
char *WEAVEC_OWNED w7(const char *s) { size_t n = strlen(s); char *p = malloc(n); if (!p) return NULL; memcpy(p, s, n); p[n] = 0; return p; } // expected-error {{'p[n]' is always out of bounds: 'p' has 'n' elements [weavec-safe:index-bound]}}
void w8(void) { int *p = malloc(4 * sizeof *p); if (!p) return; p[4] = 1; free(p); } // expected-error {{'p[4]' is always out of bounds: 'p' has 4 elements [weavec-safe:index-bound]}}
void w9(void) { int *p = calloc(4, sizeof *p); if (!p) return; for (int i = 0; i <= 4; i++) p[i] = 1; free(p); } // expected-error {{'p[i]' is out of bounds in the last turn of its loop, which goes on while 'i <= 4': 'p' has 4 elements [weavec-safe:index-bound]}}
char *WEAVEC_OWNED x1(const char *s) { char *p = malloc(strlen(s)); if (p) strcpy(p, s); return p; } // expected-error {{'strcpy' always writes past the end of 'p': 'p' has 'strlen(s)' elements [weavec-safe:index-bound]}}
char *WEAVEC_OWNED x2(const char *s) { char *p = malloc(strlen(s) + 1); if (p) strcpy(p, s); return p; }
char *WEAVEC_OWNED x3(const char *s) { size_t n = strlen(s); char *p = malloc(n + 1); if (!p) return NULL; memcpy(p, s, n); p[n] = 0; return p; }
char *WEAVEC_OWNED x4(const char *s) { size_t n = strlen(s) + 1; char *p = malloc(n); if (!p) return NULL; memcpy(p, s, n); return p; }
char *WEAVEC_OWNED x5(const struct buf *b) { char *p = malloc(b->len); if (!p) return NULL; memcpy(p, b->data, b->len); p[b->len] = 0; return p; } // expected-error {{'p[b->len]' is always out of bounds: 'p' has 'b->len' elements [weavec-safe:index-bound]}}
char *WEAVEC_OWNED x6(const struct buf *b) { char *p = malloc(b->len + 1); if (!p) return NULL; memcpy(p, b->data, b->len); p[b->len] = 0; return p; }
int x7(size_t n) { int *t = malloc(n * sizeof(int)); if (!t) return 0; for (size_t i = 0; i < n; i++) t[i] = 0; int r = t[n]; free(t); return r; } // expected-error {{'t[n]' is always out of bounds: 't' has 'n' elements [weavec-safe:index-bound]}}
int x8(size_t n) { int *t = malloc((n + 1) * sizeof(int)); if (!t) return 0; for (size_t i = 0; i <= n; i++) t[i] = 0; int r = t[n]; free(t); return r; }
int x9(size_t n) { int *t = malloc(n * sizeof(int)); n = n / 2; if (!t || !n) { free(t); return 0; } t[n] = 1; int r = t[n]; free(t); return r; }
int y1(size_t n) { int *t; t = malloc(n * sizeof(int)); if (!t) return 0; t[n] = 1; free(t); return 0; } // expected-error {{'t[n]' is always out of bounds: 't' has 'n' elements [weavec-safe:index-bound]}}
int y2(size_t n) { char *t = malloc(n); if (!t) return 0; char *q = realloc(t, n + 1); if (!q) { free(t); return 0; } q[n] = 1; free(q); return 0; }
int y3(size_t n) { char *t = malloc(n); if (!t) return 0; { char *q = realloc(t, n + 1); if (!q) { free(t); return 0; } t = q; } t[n] = 1; free(t); return 0; }
int y4(const int *WEAVEC_COUNTED_BY(n) a, int n) { int s = 0; for (int i = 0; i < n; i++) s += a[i] - a[i - 1]; return s; } // expected-error {{'a[i - 1]' is out of bounds in the first turn of its loop, where 'i' is '0': 'a' has 'n' elements [weavec-safe:index-bound]}}
int y5(const int *WEAVEC_COUNTED_BY(n) a, int n) { int s = 0; for (int i = 1; i < n; i++) s += a[i] - a[i - 1]; return s; }
int y6(const int *WEAVEC_COUNTED_BY(n) a, int n) { int s = 0; for (int i = 0; i < n; i++) s += a[i] - (i > 0 ? a[i - 1] : 0); return s; }
int y7(const int *WEAVEC_COUNTED_BY(n) a, int n) { int s = 0; for (int i = n - 1; i >= 0; i--) s += a[i] - a[i - 1]; return s; } // expected-error {{'a[i - 1]' is out of bounds in the last turn of its loop, which goes on while 'i >= 0': 'a' has 'n' elements [weavec-safe:index-bound]}}
int y8(const int *WEAVEC_COUNTED_BY(n) a, int n) { int s = 0; for (int i = n; i > 0; i--) s += a[i - 1]; return s; }
int y9(const int *WEAVEC_COUNTED_BY(n) a, int n) { int s = 0; for (int i = n; i-- > 0;) s += a[i]; return s; }
int z1(const int *WEAVEC_COUNTED_BY(n) a, int n) { int s = 0, i = 0; while (i < n) { s += a[i]; i += 1; } return s; }
int z2(const int *WEAVEC_COUNTED_BY(n) a, int n) { int s = 0, i = 0; while (i < n) { s += a[i + 1]; i += 2; } return s; }
void z3(const struct buf *b) { char *t = malloc(b->cap); if (t) memcpy(t, b->data, b->cap + 1); free(t); } // expected-error {{'memcpy' is given a count past the end of 't': 't' has 'b->cap' elements [weavec-safe:index-bound]}}
int z4(size_t n) { int s = 0; for (size_t k = 0; k < 3; k++) { size_t m = n + k; char *p = malloc(m); if (p) { p[n] = 0; s += p[0]; } free(p); } return s; }
int z5(size_t n) { char *p = NULL; int s = 0; for (size_t k = 0; k < 3; k++) { size_t m = n + k; if (p) s += p[m]; free(p); p = malloc(m); } free(p); return s; }
static void more(size_t *n) { ++*n; }
int z6(size_t n) { more(&n); char *p = malloc(n); if (!p) return 0; more(&n); p[n - 2] = 0; free(p); return 0; }
int z7(size_t n) { char *p = malloc(n); if (!p) return 0; more(&n); p[n] = 0; free(p); return 0; }
int z8(struct buf *b) { char *p = malloc(b->cap); if (!p) return 0; b->cap--; int r = p[b->cap]; free(p); return r; }
int z9(void) { int a[4] = {0}, s = 0; for (int i = 0; i != 5; i++) s += a[i]; return s; } // expected-error {{'a[i]' is out of bounds in the last turn of its loop, which goes on while 'i != 5': 'a' has 4 elements [weavec-safe:index-bound]}}
int q1(void) { int a[4] = {0}, s = 0; for (int i = 4; i < 4; i++) s += a[i]; return s; }
int q2(size_t n) { struct buf *b = calloc(n, sizeof *b); if (!b) return 0; b[n].len = 1; for (size_t i = 0; i < n; i++) free(b[i].data); free(b); return 0; } // expected-error {{'b[n]' is always out of bounds: 'b' has 'n' elements [weavec-safe:index-bound]}}
void q3(char *WEAVEC_COUNTED_BY(n) d, size_t n, const char *s) { strncpy(d, s, n); d[n - 1] = 0; }
void q4(char *WEAVEC_COUNTED_BY(n) d, size_t n, FILE *f) { if (fgets(d, (int)n + 1, f)) d[0] = 0; } // expected-error {{'fgets' is given a count past the end of 'd': 'd' has 'n' elements [weavec-safe:index-bound]}}
int q5(size_t n) { int *t = malloc(n * sizeof *t); if (!t) return 0; memset(t, 0, n * sizeof *t); free(t); return 0; }
int q6(size_t n) { int *t = malloc(n); if (!t) return 0; free(t); return 0; }
