// RFC 0070 §2: a block that refers to a local or to what a caller lent is
// given to no function that may keep it.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <weavec.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
struct lexer { const char *WEAVEC_BORROWED at; int line; };
struct parser { struct lexer *WEAVEC_OWNED lx; int n; };
struct lexer *WEAVEC_OWNED lexer_new(const char *src WEAVEC_LIFETIMEBOUND);
void lexer_free(struct lexer *WEAVEC_OWNED lx);
void push(struct parser *p, struct lexer *WEAVEC_OWNED lx);
void log_free(FILE *f, struct lexer *WEAVEC_OWNED lx);
struct parser *WEAVEC_OWNED parser_new(const char *src WEAVEC_LIFETIMEBOUND) {
  struct parser *p = calloc(1, sizeof *p);
  if (p == NULL) return NULL;
  p->lx = lexer_new(src);
  if (p->lx == NULL) { free(p); return NULL; }
  return p;
}
void parser_free(struct parser *WEAVEC_OWNED p) { if (p) { lexer_free(p->lx); free(p); } }
void ok1(const char *t) { struct lexer *l = lexer_new(t); log_free(stderr, l); }
void ok2(void) { char b[4] = "ab"; struct parser *p = parser_new(b); parser_free(p); }
void ok3(const char *t) { lexer_free(lexer_new(t)); }
// expected-error@+1 {{what 'lexer_new(t)' owns refers to 't', which is borrowed for this call, and cannot be given to what may keep it longer [weavec-safe:escape]}}
void bad1(struct parser *p, const char *t) { push(p, lexer_new(t)); }
// expected-error@+1 {{what 'lexer_new(b)' owns refers to local 'b', and cannot be given to what may keep it longer [weavec-safe:escape]}}
void bad2(struct parser *p) { char b[4] = "ab"; push(p, lexer_new(b)); }
// expected-error@+1 {{what 'p' owns refers to local 'b', and cannot be returned [weavec-safe:escape]}}
struct parser *WEAVEC_OWNED bad3(void) { char b[4] = "ab"; struct parser *p = calloc(1, sizeof *p); if (p == NULL) return NULL; p->lx = lexer_new(b); return p; }
// (`*out` then refers to `t`, as this file alone sees: RFC 0072 §2.)
void keep4(struct parser *WEAVEC_OWNED *out, const char *t) { struct parser *p = parser_new(t); parser_free(*out); *out = p; }
void local(void) { char b[4] = "ab"; struct parser p = {0}; p.lx = lexer_new(b); lexer_free(p.lx); }
void local2(const char *t) { struct parser p = {0}; push(&p, lexer_new(t)); lexer_free(p.lx); }
struct parser *WEAVEC_OWNED ok4(const char *src WEAVEC_LIFETIMEBOUND) { struct parser *p = calloc(1, sizeof *p); if (p) push(p, lexer_new(src)); return p; }
// expected-error@+1 {{what 'p' owns refers to local 'b', and cannot be returned [weavec-safe:escape]}}
struct parser *WEAVEC_OWNED bad5(void) { char b[4] = "ab"; struct parser *p = calloc(1, sizeof *p); if (p) push(p, lexer_new(b)); return p; }
// expected-error@+1 2 {{'p' points into what 't' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
int bad6(void) { char *t = strdup("ab"); if (!t) return 1; struct parser *p = NULL; keep4(&p, t); free(t); int c = p ? p->n : 0; parser_free(p); return c; }
int ok5(void) { char *t = strdup("ab"); if (!t) return 1; struct parser *p = NULL; keep4(&p, t); int c = p ? p->n : 0; parser_free(p); free(t); return c; }
// expected-error@+1 {{what 'p' owns refers to local 't', and cannot be returned [weavec-safe:escape]}}
struct parser *WEAVEC_OWNED bad7(void) { char t[3] = "a"; struct parser *p = NULL; keep4(&p, t); return p; }
