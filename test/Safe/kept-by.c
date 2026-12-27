// RFC 0069 §1 and §2: a parameter that says WEAVEC_KEPT_BY is stored in a
// WEAVEC_BORROWED member of the struct that another points to. The body keeps
// it there and nowhere else, and a caller's struct holds a borrow of what the
// caller gave until it is assigned again.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
struct lexer {
  const char *WEAVEC_BORROWED at, *WEAVEC_BORROWED end;
  int line;
};
struct parser {
  struct lexer lx;
  int depth;
};
struct config {
  char name[8];
  const char *WEAVEC_BORROWED text;
};
struct ref {
  struct lexer *lx;
};
struct box {
  char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED text;
};
struct lexer global;
struct lexer *WEAVEC_OWNED lexer_new(void);
void drop(struct box *b);
// (The declarations that a header would hold.)
void lexer_set(struct lexer *lx, const char *WEAVEC_KEPT_BY(lx) s);
void lexer_two(struct lexer *a, struct lexer *b, const char *WEAVEC_KEPT_BY(a) s,
               const char *WEAVEC_KEPT_BY(b) t);
void lexer_init(struct lexer *lx, const char *WEAVEC_KEPT_BY(lx) s, size_t n) {
  lx->at = s;
  lx->end = s + n;
  lx->line = 1;
}
// Kept in the struct within, and in one that a local points to.
void parser_init(struct parser *p, const char *WEAVEC_KEPT_BY(p) s, size_t n) {
  lexer_init(&p->lx, s, n);
}
void parser_again(struct parser *p, const char *WEAVEC_KEPT_BY(p) s) {
  struct lexer *lx = &p->lx;
  lx->at = s;
  lexer_set(lx, s);
}
// A part of what the parameter points to.
void of_name(struct lexer *lx, struct config *WEAVEC_KEPT_BY(lx) c) {
  lx->at = c->name;
}
// A caller's local holds a borrow of what it gives.
int first(const char *s, size_t n) {
  struct lexer lx;
  lexer_init(&lx, s, n);
  return *lx.at;
}
int nested(const char *s, size_t n) {
  struct parser p = {0};
  parser_init(&p, s, n);
  return *p.lx.at;
}
int element(const char *s) {
  struct lexer v[2] = {0};
  lexer_set(&v[1], s);
  lexer_set(v, s);
  return v[1].line;
}
const char *out(const char *s WEAVEC_LIFETIMEBOUND) {
  struct lexer lx;
  lexer_init(&lx, s, 1);
  return lx.at;
}
// What only this file declares needs to say nothing.
static void only_here(struct lexer *lx, const char *s) { lx->at = s; }
int unsaid(const char *s) {
  struct lexer lx = {0};
  only_here(&lx, s);
  return *lx.at;
}

// Kept, but not by what it says.
void other(struct lexer *a, struct lexer *b, const char *WEAVEC_KEPT_BY(a) s) {
// expected-error@+1 {{'s' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
  b->at = s;
}
void other_call(struct lexer *a, struct lexer *b, const char *WEAVEC_KEPT_BY(a) s) {
// expected-error@+1 {{'s' is borrowed for this call and cannot be passed to 'lexer_set', which keeps it in a struct that is not this function's [weavec-safe:escape]}}
  lexer_set(b, s);
}
void in_global(struct lexer *lx, const char *WEAVEC_KEPT_BY(lx) s) {
// expected-error@+1 {{'s' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
  global.at = s;
  lx->line = 0;
}
void given_global(const char *s) {
// expected-error@+1 {{'s' is borrowed for this call and cannot be passed to 'lexer_set', which keeps it in a struct that is not this function's [weavec-safe:escape]}}
  lexer_set(&global, s);
}
void set_again(struct lexer *lx, const char *WEAVEC_KEPT_BY(lx) s) {
  lx = &global;
// expected-error@+1 {{'s' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
  lx->at = s;
}
void behind(struct ref *r, const char *s) {
// expected-error@+1 {{'s' is borrowed for this call and cannot be passed to 'lexer_set', which keeps it in a struct that is not this function's [weavec-safe:escape]}}
  lexer_set(r->lx, s);
}
// (What a member of the parameter's struct borrows is not the parameter's.)
void of_text(struct lexer *lx, struct config *WEAVEC_KEPT_BY(lx) c) {
// expected-error@+1 {{'c' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
  lx->at = c->text;
}

// Used after the block that is kept ended.
int freed(void) {
  char *t = strdup("abc");
  if (!t)
    return 0;
  struct lexer lx;
  lexer_init(&lx, t, 3);
  free(t);
// expected-error@+1 {{'lx.at' points into what 't' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  return *lx.at;
}
int freed_within(void) {
  char *t = strdup("abc");
  if (!t)
    return 0;
  struct parser p = {0};
  parser_init(&p, t, 3);
  free(t);
// expected-error@+1 {{'p.lx.at' points into what 't' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  return *p.lx.at;
}
int freed_here(void) {
  char *t = strdup("abc");
  if (!t)
    return 0;
  struct lexer lx = {0};
  only_here(&lx, t);
  free(t);
// expected-error@+1 {{'lx.at' points into what 't' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  return *lx.at;
}
int dropped(struct box *b) {
  struct lexer lx = {0};
  lexer_set(&lx, b->text);
  drop(b);
// expected-error@+1 {{'lx.at' was taken from 'b' before the call to 'drop', which may release or replace what 'b' owns [weavec-safe:stale-borrow]}}
  return *lx.at;
}
int copied(struct box *b) {
  struct lexer lx = {0};
  lexer_set(&lx, b->text);
  struct lexer copy = lx;
  drop(b);
// expected-error@+1 {{'copy.at' was taken from 'b' before the call to 'drop', which may release or replace what 'b' owns [weavec-safe:stale-borrow]}}
  return *copy.at;
}
// RFC 0070 §3: a block that this function made may refer to it.
void made(const char *s) {
  struct lexer *lx = lexer_new();
  if (!lx)
    return;
  lexer_set(lx, s);
  free(lx);
}
struct lexer *kept_lexer;
void longer(const char *s) {
// expected-error@+1 {{'s' is borrowed for this call and cannot be passed to 'lexer_set', which keeps it in a struct that is not this function's [weavec-safe:escape]}}
  lexer_set(kept_lexer, s);
}
// Each is held by what it was given to, and by nothing else.
int apart(void) {
  char *t = strdup("abc"), *u = strdup("abc");
  if (!t || !u) {
    free(t);
    free(u);
    return 0;
  }
  struct lexer a = {0}, b = {0};
  lexer_two(&a, &b, t, u);
  free(t);
  const int c = *b.at;
  free(u);
  return c;
}
int not_apart(void) {
  char *t = strdup("abc"), *u = strdup("abc");
  if (!t || !u) {
    free(t);
    free(u);
    return 0;
  }
  struct lexer a = {0}, b = {0};
  lexer_two(&a, &b, t, u);
  free(t);
// expected-error@+1 {{'a.at' points into what 't' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  const int c = *a.at;
  free(u);
  return c;
}
