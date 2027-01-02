// RFC 0070 §1 to §3: a block that this function made may borrow, and goes only
// where what it borrows is there as long.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <weavec.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
struct lexer { const char *WEAVEC_BORROWED at; int line; };
/* 1: a block that holds a parameter, returned with it. */
struct lexer *WEAVEC_OWNED lexer_new(const char *src WEAVEC_LIFETIMEBOUND) {
  struct lexer *lx = malloc(sizeof *lx);
  if (lx == NULL) return NULL;
  lx->at = src; lx->line = 1;
  return lx;
}
void lexer_free(struct lexer *WEAVEC_OWNED lx) { free(lx); }
int lexer_next(struct lexer *lx) { return *lx->at ? *lx->at++ : 0; }
/* 2: unsaid, header function */
struct lexer *WEAVEC_OWNED lexer_two(const char *src) {
  struct lexer *lx = calloc(1, sizeof *lx);
  if (lx != NULL) lx->at = src;
  return lx;
}
static int sum(const char *t) { struct lexer *lx = lexer_new(t); int n = 0, c; if (!lx) return 0; while ((c = lexer_next(lx))) n += c; lexer_free(lx); return n; }
static int local(void) { char b[8] = "xyz"; struct lexer *lx = lexer_two(b); int c = lx ? lexer_next(lx) : 0; lexer_free(lx); return c; }
struct keep { struct lexer *WEAVEC_OWNED lx; };
// (It keeps `t` in `*k`, as this file alone sees: RFC 0072 §2.)
void keep1(struct keep *k, const char *t) { lexer_free(k->lx); k->lx = lexer_new(t); }
// expected-error@+1 {{what 'l' owns refers to local 'b', and cannot be stored where it outlives the call [weavec-safe:escape]}}
void bad2(struct keep *k) { char b[4] = "ab"; struct lexer *l = lexer_two(b); lexer_free(k->lx); k->lx = l; }
void keep3(struct keep *k, const char *t) { struct lexer *l = malloc(sizeof *l); if (!l) return; l->at = t; l->line = 0; lexer_free(k->lx); k->lx = l; }
// expected-error@+2 {{'l' points into what 't' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
// expected-error@+1 {{'l' points into what 't' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
int bad4(void) { char *t = strdup("abc"); if (!t) return 0; struct lexer *l = lexer_new(t); free(t); int c = l ? lexer_next(l) : 0; lexer_free(l); return c; }
int bad5(void) { char *t = strdup("abc"); if (!t) return 0; struct lexer *l = malloc(sizeof *l); if (!l) { free(t); return 0; } l->at = t; l->line = 0; free(t); int c = lexer_next(l); lexer_free(l); return c; }
static struct lexer *WEAVEC_OWNED lexer_three(const char *src) { return lexer_two(src); }
// expected-error@+1 {{the address of local 'b' cannot be returned: it is gone when 'bad6' returns [weavec-safe:escape]}}
struct lexer *WEAVEC_OWNED bad6(void) { char b[4] = "ab"; return lexer_three(b); }
static struct lexer *WEAVEC_OWNED kept;
// expected-error@+1 {{what 'l' owns refers to 't', which is borrowed for this call, and cannot be stored where it outlives the call [weavec-safe:escape]}}
void bad7(const char *t) { struct lexer *l = lexer_new(t); lexer_free(kept); kept = l; }
// expected-error@+1 2 {{'*k.lx' points into what 't' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
int bad8(void) { char *t = strdup("a"); if (!t) return 1; struct keep k = {0}; keep1(&k, t); free(t); int c = k.lx ? lexer_next(k.lx) : 0; lexer_free(k.lx); return c; }
// expected-error@+1 2 {{'*k.lx' points into what 't' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
int bad9(void) { char *t = strdup("a"); if (!t) return 1; struct keep k = {0}; keep3(&k, t); free(t); int c = k.lx ? lexer_next(k.lx) : 0; lexer_free(k.lx); return c; }
