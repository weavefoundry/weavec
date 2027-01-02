// RFC 0063 amendment 7: what a function returns says what its tests of the same
// value said before: `if (s != 0) close(t); return s;` takes the block exactly
// when it returns 0.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include "Inputs/ownership-result-paths.h"
int g1(struct thing WEAVEC_OWNED_IF(return == 0) *t) { *t = (struct thing){0}; t->name = strdup("x"); int s = load(&t->fd); if (s != 0) thing_close(t); return s; }
int g2(struct thing WEAVEC_OWNED_IF(return == 0) *t) { *t = (struct thing){0}; t->name = strdup("x"); int s = load(&t->fd); if (s) thing_close(t); return s; }
int g3(struct thing WEAVEC_OWNED_IF(return >= 0) *t) { *t = (struct thing){0}; t->name = strdup("x"); int s = load(&t->fd); if (s < 0) thing_close(t); return s; }
// expected-error@+1 {{returning 's', which may be negative, while 't->name' may own a block, and with 'WEAVEC_OWNED_IF(return >= 0)' the caller does not look for one then [weavec-safe:owner-leak]}}
int g4(struct thing WEAVEC_OWNED_IF(return >= 0) *t) { *t = (struct thing){0}; t->name = strdup("x"); int s = load(&t->fd); if (s == -1) thing_close(t); return s; }
// expected-error@+1 {{returning 's', which may be negative, while 't->name' may own a block, and with 'WEAVEC_OWNED_IF(return == 0)' the caller does not look for one then [weavec-safe:owner-leak]}}
int g5(struct thing WEAVEC_OWNED_IF(return == 0) *t) { *t = (struct thing){0}; t->name = strdup("x"); int s = load(&t->fd); if (s < 0) thing_close(t); return s; }
// expected-error@+1 {{returning 's', which may be negative, while 't->name' may own a block, and with 'WEAVEC_OWNED_IF(return == 0)' the caller does not look for one then [weavec-safe:owner-leak]}}
int g6(struct thing WEAVEC_OWNED_IF(return == 0) *t) { *t = (struct thing){0}; t->name = strdup("x"); int s = load(&t->fd); if (s != 0) thing_close(t); s = load(&t->fd); return s; }
int g7(struct thing WEAVEC_OWNED_IF(return != 0) *t) { *t = (struct thing){0}; t->name = strdup("x"); int s = load(&t->fd); if (s != 0) thing_close(t); return s == 0; }
// expected-error@+1 {{returning a negative number while 't->name' may own a block, and with 'WEAVEC_OWNED_IF(return == 0)' the caller does not look for one then [weavec-safe:owner-leak]}}
int g8(struct thing WEAVEC_OWNED_IF(return == 0) *t) { *t = (struct thing){0}; t->name = strdup("x"); int s = load(&t->fd); if (s != 0) thing_close(t); return s == 0; }
bool g9(struct thing WEAVEC_OWNED_IF(return != 0) *t) { *t = (struct thing){0}; t->name = strdup("x"); bool ok = load(&t->fd) == 0; if (!ok) thing_close(t); return ok; }
// expected-error@+1 {{returning false while 't->name' may own a block, and with 'WEAVEC_OWNED_IF(return != 0)' the caller does not look for one then [weavec-safe:owner-leak]}}
bool g10(struct thing WEAVEC_OWNED_IF(return != 0) *t) { *t = (struct thing){0}; t->name = strdup("x"); bool ok = load(&t->fd) == 0; if (ok) thing_close(t); return ok; }
int g11(struct thing WEAVEC_OWNED_IF(return == 0) *t) { *t = (struct thing){0}; t->name = strdup("x"); int s = load(&t->fd); if (!s) s = load(&t->fd); if (s != 0) thing_close(t); return s; }
// expected-error@+1 {{returning 's', which may be negative, while 't->name' may own a block, and with 'WEAVEC_OWNED_IF(return == 0)' the caller does not look for one then [weavec-safe:owner-leak]}}
int g12(struct thing WEAVEC_OWNED_IF(return == 0) *t) { *t = (struct thing){0}; t->name = strdup("x"); int s = load(&t->fd); if (s == 0) s = load(&t->fd); else thing_close(t); return s; }
int g13(struct thing WEAVEC_OWNED_IF(return == 0) *t) { *t = (struct thing){0}; t->name = strdup("x"); int s = load(&t->fd); if (s != 0) { thing_close(t); s = 0; } return s; }
int g14(struct thing WEAVEC_OWNED_IF(return == 0) *t) { *t = (struct thing){0}; t->name = strdup("x"); int s = load(&t->fd); if (s != 0) thing_close(t); if (s > 0) s = -1; return s; }
int g15(struct thing WEAVEC_OWNED_IF(return == 0) *t) { *t = (struct thing){0}; t->name = strdup("x"); int s = load(&t->fd); if (s != 0) thing_close(t); return s ? -1 : 0; }
int g16(struct thing WEAVEC_OWNED_IF(return == 0) *t) { *t = (struct thing){0}; t->name = strdup("x"); t->status = load(&t->fd); if (t->status != 0) { free(t->name); t->name = NULL; } return t->status; }
int g17(struct thing WEAVEC_OWNED_IF(return == 0) *t) { *t = (struct thing){0}; t->name = strdup("x"); int s = load(&t->fd); if (s != 0) goto fail; return 0; fail: thing_close(t); return s; }
// expected-error@+1 {{returning a negative number while 't->name' may own a block, and with 'WEAVEC_OWNED_IF(return == 0)' the caller does not look for one then [weavec-safe:owner-leak]}}
int g18(struct thing WEAVEC_OWNED_IF(return == 0) *t) { *t = (struct thing){0}; t->name = strdup("x"); int s = load(&t->fd); if (s != 0) thing_close(t); return -s; }
// expected-error@+1 {{returning a negative number while 't->name' may own a block, and with 'WEAVEC_OWNED_IF(return == 0)' the caller does not look for one then [weavec-safe:owner-leak]}}
int g19(struct thing WEAVEC_OWNED_IF(return == 0) *t) { *t = (struct thing){0}; t->name = strdup("x"); int s = load(&t->fd); if (s != 0) thing_close(t); return s ? 0 : -1; }
// expected-error@+1 {{returning a negative number while 't->name' may own a block, and with 'WEAVEC_OWNED_IF(return == 0)' the caller does not look for one then [weavec-safe:owner-leak]}}
int g20(struct thing WEAVEC_OWNED_IF(return == 0) *t) { *t = (struct thing){0}; t->name = strdup("x"); int s = load(&t->fd); if (s < 0) thing_close(t); return s ? -1 : 0; }
int g21(struct thing WEAVEC_OWNED_IF(return == 0) *t) { *t = (struct thing){0}; t->name = strdup("x"); int s = load(&t->fd); if (s < 0) thing_close(t); return s < 0 ? s : 0; }
// expected-error@+1 {{returning a negative number while 't->name' may own a block, and with 'WEAVEC_OWNED_IF(return == 0)' the caller does not look for one then [weavec-safe:owner-leak]}}
int g22(struct thing WEAVEC_OWNED_IF(return == 0) *t) { *t = (struct thing){0}; t->name = strdup("x"); int s = load(&t->fd); if (s < 0) thing_close(t); return s < 0 ? 0 : s; }
int g23(struct thing WEAVEC_OWNED_IF(return == 0) *t, int n) { *t = (struct thing){0}; t->name = strdup("x"); int s = 1; while (n-- > 0 && s != 0) s = load(&t->fd); if (s != 0) thing_close(t); return s; }
// expected-error@+1 {{returning 's', which may be negative, while 't->name' may own a block, and with 'WEAVEC_OWNED_IF(return == 0)' the caller does not look for one then [weavec-safe:owner-leak]}}
int g24(struct thing WEAVEC_OWNED_IF(return == 0) *t, int s) { *t = (struct thing){0}; t->name = strdup("x"); if (s != 0) { thing_close(t); } else { s = 1; } return s; }
