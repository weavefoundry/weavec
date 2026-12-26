// RFC 0041 amendment 30: what a WEAVEC_BORROWED field of a struct holds may be
// stored in another one of the same struct, as a lexer's place in its token;
// the caller's struct then holds it in both.
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// RUN: rm -rf %t && mkdir -p %t && cp %s %t/lexer.c
// RUN: %weavec fix %t/lexer.c -- -DFIX | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --check-prefix=FIXED < %t/lexer.c
// RUN: %weavec_cc -O2 -fweavec-safe -DRUN %s -o %t/run && %t/run | FileCheck %s --check-prefix=OUT
// OUT: 3 words, last 'end'
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

#ifdef FIX
// FIX: no errors after
// FIXED: struct plain { const char *WEAVEC_BORROWED start; size_t length; };
struct plain { const char *start; size_t length; };
struct reader { const char *WEAVEC_BORROWED at; struct plain token; };
void step(struct reader *r) {
  r->token.start = r->at;
  while (*r->at)
    r->at++;
  r->token.length = (size_t)(r->at - r->token.start);
}
#else
struct token { const char *WEAVEC_BORROWED start; size_t length; };
struct lexer {
  const char *WEAVEC_BORROWED at;
  struct token token;
  char text[16];
};
static int next(struct lexer *l) {
  while (isspace((unsigned char)*l->at))
    l->at++;
  l->token.start = l->at;
  const char *end = l->at;
  while (isalnum((unsigned char)*end))
    end++;
  l->at = end;
  l->token.length = (size_t)(end - l->token.start);
  return l->token.length != 0;
}
double number(struct lexer *l) {
  char *end;
  const double value = strtod(l->at, &end);
  l->at = end;
  const char *comma = strchr(l->at, ',');
  (*l).token.start = comma ? comma + 1 : l->at;
  return value;
}
int main(void) {
  struct lexer l = {.at = "two words end"};
  int count = 0;
  while (next(&l))
    count++;
  l.at = "end";
  if (next(&l))
    printf("%d words, last '%.*s'\n", count, (int)l.token.length, l.token.start);
  return 0;
}
#ifndef RUN
// A struct in it, copied to another one in it.
struct parser {
  struct token current, previous;
  struct token kept[2];
};
void step_parser(struct parser *p) {
  p->previous = p->current;
}
void step_other(struct parser *p, struct parser *other) {
  other->previous = p->current; // expected-error {{'p' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
}
// Not a pointer into the struct, nor one from elsewhere.
void inside(struct lexer *l) {
  l->at = l->text; // expected-error {{'l' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
}
void either(struct lexer *l, int c) {
  const char *at = l->at;
  if (c)
    at = l->text;
  l->token.start = at; // expected-error {{'l' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
}
void given(struct lexer *l, const char *text) {
  l->token.start = text; // expected-error {{'text' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
}
void across(struct lexer *l, struct lexer *m) {
  l->token.start = m->at; // expected-error {{'m' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
}
void moved(struct lexer *l, struct lexer *m) {
  const char *at = l->at;
  l = m;
  l->token.start = at; // expected-error {{is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
}
// The caller's struct holds it in both fields after the call.
int stale(void) {
  char *WEAVEC_OWNED text = strdup("one two");
  if (!text)
    return 0;
  struct lexer l = {.at = text};
  next(&l);
  l.at = "";
  free(text);
  return *l.token.start; // expected-error {{'l.token.start' points into what 'text' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
}
int stale_through(void) {
  char *WEAVEC_OWNED text = strdup("one two");
  if (!text)
    return 0;
  struct lexer l = {.at = text};
  struct lexer *p = &l;
  next(p);
  p->at = "";
  free(text);
  return *p->token.start; // expected-error {{points into what 'text' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
}
#endif
#endif
