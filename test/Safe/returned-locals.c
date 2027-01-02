// RFC 0043 amendment 220: a pointer that may point to a local when it is
// returned.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <weavec.h>
static const char none[] = "none";
// expected-error@+1 {{'r' may point to local 'b', and cannot be returned: it is gone when 'a1' returns [weavec-safe:escape]}}
const char *a1(int k) { char b[16]; snprintf(b, sizeof b, "%d", k); const char *r = none; if (k > 0) r = b; return r; }
// expected-error@+1 {{'r' may point to local 'b', and cannot be returned: it is gone when 'a2' returns [weavec-safe:escape]}}
const char *a2(int k) { char b[16]; snprintf(b, sizeof b, "%d", k); const char *r = NULL; if (k > 0) r = b; return r; }
// expected-error@+1 {{the address of local 'b' cannot be returned: it is gone when 'a3' returns [weavec-safe:escape]}}
const char *a3(int k) { char b[16]; snprintf(b, sizeof b, "%d", k); return k > 0 ? b : none; }
// expected-error@+1 {{'p' may point to local 'v', and cannot be returned: it is gone when 'a4' returns [weavec-safe:escape]}}
int *a4(int *q WEAVEC_LIFETIMEBOUND, int k) { int v = k; int *p = &v; if (*p < 3) p = q; return p; }
// expected-error@+1 {{the address of local 'v' cannot be returned: it is gone when 'a5' returns [weavec-safe:escape]}}
int *a5(int k) { int v[4] = {0}; int *p = v; for (int i = 0; i < 4; i++) if (v[i] == k) p = &v[i]; return p; }
// expected-error@+1 {{'p' may point to local 'v', and cannot be returned: it is gone when 'a6' returns [weavec-safe:escape]}}
int *a6(int k) { int v[4] = {0}; int *p = NULL; for (int i = 0; i < 4; i++) if (v[i] == k) p = v + i; return p; }
// expected-error@+1 {{the address of local 'b' cannot be returned: it is gone when 'a7' returns [weavec-safe:escape]}}
const char *a7(const char *s WEAVEC_LIFETIMEBOUND, char c) { char b[8]; snprintf(b, sizeof b, "%s", s); const char *p = strchr(b, c); return p; }
// expected-error@+1 {{the address of local 'b' cannot be returned: it is gone when 'a8' returns [weavec-safe:escape]}}
const char *a8(const char *s WEAVEC_LIFETIMEBOUND, char c) { char b[8]; snprintf(b, sizeof b, "%s", s); const char *p = strchr(b, c); return p ? p : s; }
// expected-error@+1 {{'p + 1' may point to local 'b', and cannot be returned: it is gone when 'a9' returns [weavec-safe:escape]}}
const char *a9(const char *s WEAVEC_LIFETIMEBOUND, char c) { char b[8]; snprintf(b, sizeof b, "%s", s); const char *p = strchr(b, c); if (!p) p = s; return p + 1; }
struct s { int n; int a[4]; };
// expected-error@+1 {{the address of parameter 'x' cannot be returned: it is gone when 'b1' returns [weavec-safe:escape]}}
int *b1(struct s x) { return &x.a[1]; }
// expected-error@+1 {{'p' may point to local 'x', and cannot be returned: it is gone when 'b2' returns [weavec-safe:escape]}}
int *b2(struct s x, int k) { int *p = NULL; if (k) p = &x.n; return p; }
// expected-error@+1 {{'&u->n' may point to local 'c', and cannot be returned: it is gone when 'b3' returns [weavec-safe:escape]}}
int *b3(struct s *x WEAVEC_LIFETIMEBOUND, int k) { struct s c = *x; struct s *u = x; if (k) u = &c; return &u->n; }
// expected-error@+1 {{'u->a' may point to local 'c', and cannot be returned: it is gone when 'b4' returns [weavec-safe:escape]}}
int *b4(struct s *x WEAVEC_LIFETIMEBOUND, int k) { struct s c = *x; struct s *u = x; if (k) u = &c; return u->a; }
// expected-error@+1 {{the address of local 'c' cannot be returned: it is gone when 'b5' returns [weavec-safe:escape]}}
struct s *b5(struct s *x WEAVEC_LIFETIMEBOUND, int k) { struct s c = *x; struct s *u = &c; if (u->n) return x; return u; }
static int *pick(int *a, int *b, int k) { return k ? a : b; }
// expected-error@+1 {{the address of local 'v' cannot be returned: it is gone when 'b6' returns [weavec-safe:escape]}}
int *b6(int *q WEAVEC_LIFETIMEBOUND, int k) { int v = k; return pick(q, &v, k); }
// expected-error@+1 {{the address of local 'v' cannot be returned: it is gone when 'b7' returns [weavec-safe:escape]}}
int *b7(int *q WEAVEC_LIFETIMEBOUND, int k) { int v = k; int *r = pick(q, &v, k); *r = 1; return r; }
/* fine */
const char *g1(int k, char b[16]) { snprintf(b, 16, "%d", k); const char *r = none; if (k > 0) r = b; return r; }
const char *g2(int k) { char b[16]; snprintf(b, sizeof b, "%d", k); const char *r = b; if (r[0] == '1') r = "one"; else r = none; return r; }
int *g3(int k, int *q WEAVEC_LIFETIMEBOUND) { int v = k; int *p = &v; k = *p; p = 0; return k ? p : q; }
int *g4(int k, int *q WEAVEC_LIFETIMEBOUND) { int v = k; int *p = NULL; if (k) { p = &v; *p += 1; return q + *p; } return p; }
char *WEAVEC_OWNED g5(int k) { char b[16]; char *p = b; snprintf(b, sizeof b, "%d", k); while (*p == '0') p++; return strdup(p); }
int g6(int k) { int v[4] = {0}; int *p = v; return p[k & 3]; }
const char *g7(const char *s WEAVEC_LIFETIMEBOUND, char c) { char b[8]; snprintf(b, sizeof b, "%s", s); const char *p = strchr(b, c); return p ? s + (p - b) : NULL; }
struct s *g8(struct s *x WEAVEC_LIFETIMEBOUND, int k) { struct s c = *x; struct s *u = &c; u->n += k; *x = *u; return x; }
int *g9(int *q WEAVEC_LIFETIMEBOUND, int k) { static int v; v = k; int *p = &v; if (*p < 3) p = q; return p; }
struct n { struct n *WEAVEC_OWNED next; int k; };
struct n *h1(struct n *l WEAVEC_LIFETIMEBOUND, int k) { struct n key = {.k = k}; for (; l; l = l->next) if (l->k == key.k) return l; return NULL; }
struct n *WEAVEC_OWNED h2(int k) { struct n *head = NULL; struct n *WEAVEC_OWNED *t = &head; for (int i = 0; i < k; i++) { struct n *n = calloc(1, sizeof *n); if (!n) break; n->k = i; *t = n; t = &n->next; } return head; }
struct n *h3(struct n *l WEAVEC_LIFETIMEBOUND) { struct n d = {0}; struct n *p = &d; for (; l; l = l->next) if (l->k > p->k) p = l; return p == &d ? NULL : p; }
struct tab { struct n *WEAVEC_BORROWED at[4]; };
struct n *h4(struct n *l WEAVEC_LIFETIMEBOUND) { struct n *v[4] = {l}; struct n **p = v; return p[0]; }
char *h5(char *s WEAVEC_LIFETIMEBOUND) { char *end; long v = strtol(s, &end, 10); return v ? end : s; }
const char *h6(const char *s WEAVEC_LIFETIMEBOUND) { char t[256] = {0}; const char *p = s; while (*p && !t[(unsigned char)*p]) t[(unsigned char)*p++] = 1; return p; }
void *h7(void *b WEAVEC_LIFETIMEBOUND, size_t n) { char c[8]; memcpy(c, b, n < 8 ? n : 8); return c[0] ? b : NULL; }
