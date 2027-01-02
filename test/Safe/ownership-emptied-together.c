// A chain of assignments (`e->key = e->value = NULL;`) empties every place in
// it, and a local struct may be returned after a call that returned a pointer
// into it if nothing was stored through that (RFC 0043 amendment 222, RFC 0069
// amendment 8).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct entry {
  char *WEAVEC_OWNED key;
  char *WEAVEC_OWNED value;
  int n;
};
void both(struct entry *e) {
  free(e->key);
  free(e->value);
  e->key = e->value = NULL;
}
void both_zero(struct entry *e) {
  free(e->key);
  free(e->value);
  e->value = e->key = 0;
  e->n = 0;
}
void all(struct entry *v, int n) {
  for (int i = 0; i < n; i++) {
    free(v[i].key);
    free(v[i].value);
    v[i].key = v[i].value = NULL;
  }
}
void from_the_end(struct entry *v, int n) {
  while (n > 0) {
    struct entry *e = &v[--n];
    free(e->key);
    free(e->value);
    e->key = e->value = NULL;
  }
}
void only_one(struct entry *v, int n) {
  while (n > 0) {
    struct entry *e = &v[--n];
    free(e->key);
// expected-error@+1 {{'e->value' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    free(e->value);
    e->key = NULL;
    e->n = 0;
  }
}
void put_back(struct entry *v, int i, int j) {
  char *was = v[i].key;
// expected-error@+1 {{'v[i].key = was' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  v[j].key = v[i].key = was;
}

struct token {
  int kind;
  const char *WEAVEC_BORROWED at;
};
struct lexer {
  const char *WEAVEC_BORROWED p;
  struct token now;
};
struct token *current(struct lexer *l WEAVEC_LIFETIMEBOUND);
static struct token *next(struct lexer *l) {
  l->now.at = l->p;
  return &l->now;
}
static void set(struct token *t, const char *s) { t->at = s; }
static struct lexer started(const char *s) {
  struct lexer l = {.p = s};
  next(&l);
  return l;
}
static struct lexer looked_at(const char *s) {
  struct lexer l = {.p = s};
  struct token *t = next(&l);
  if (t->kind)
    l.p++;
  return l;
}
static struct lexer at_a_word(const char *s) {
  struct lexer l = {.p = s};
  while (next(&l)->at[0] == ' ')
    l.p++;
  return l;
}
static struct lexer stored_through(const char *s) {
  struct lexer l = {.p = s};
  char b[2] = "a";
  struct token *t = next(&l);
  t->at = b;
// expected-error@+1 {{'l' holds borrowed pointers (WEAVEC_BORROWED fields), and cannot be returned [weavec-safe:escape]}}
  return l;
}
static struct lexer stored_at_once(const char *s) {
  struct lexer l = {.p = s};
  char b[2] = "a";
  next(&l)->at = b;
// expected-error@+1 {{'l' holds borrowed pointers (WEAVEC_BORROWED fields), and cannot be returned [weavec-safe:escape]}}
  return l;
}
static struct lexer given_on(const char *s) {
  struct lexer l = {.p = s};
  char b[2] = "a";
  set(next(&l), b);
// expected-error@+1 {{'l' holds borrowed pointers (WEAVEC_BORROWED fields), and cannot be returned [weavec-safe:escape]}}
  return l;
}
static struct lexer by_a_copy(const char *s) {
  struct lexer l = {.p = s};
  char b[2] = "a";
  struct token *t = current(&l);
  struct token *u = t;
  u->at = b;
// expected-error@+1 {{'l' holds borrowed pointers (WEAVEC_BORROWED fields), and cannot be returned [weavec-safe:escape]}}
  return l;
}
static struct lexer whole(const char *s) {
  struct lexer l = {.p = s};
  char b[2] = "a";
  struct token *t = current(&l);
  *t = (struct token){1, b};
// expected-error@+1 {{'l' holds borrowed pointers (WEAVEC_BORROWED fields), and cannot be returned [weavec-safe:escape]}}
  return l;
}
static struct lexer copied(const char *s) {
  struct lexer l = {.p = s};
  char b[2] = "a";
  struct token *t = current(&l);
  struct token k = {1, b};
  memcpy(t, &k, sizeof k);
// expected-error@+1 {{'l' holds borrowed pointers (WEAVEC_BORROWED fields), and cannot be returned [weavec-safe:escape]}}
  return l;
}
int use(const char *s) {
  return started(s).p[0] + looked_at(s).p[0] + at_a_word(s).p[0] +
         stored_through(s).p[0] + stored_at_once(s).p[0] + given_on(s).p[0] +
         by_a_copy(s).p[0] + whole(s).p[0] + copied(s).p[0];
}
