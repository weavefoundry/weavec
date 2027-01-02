// RFC 0069 §4: a function that keeps a parameter, or returns a pointer into
// one, is given only to a pointer whose type says so, and a call through the
// pointer is checked by that type.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
struct lexer {
  const char *WEAVEC_BORROWED at;
};
struct registry {
  const char *name;
};
static struct registry registry;
struct node {
  struct node *WEAVEC_OWNED next;
  char *WEAVEC_OWNED name;
};
typedef void initfn(struct lexer *, const char *);
typedef void keptfn(struct lexer *lx, const char *WEAVEC_KEPT_BY(lx) s);
typedef void escapesfn(struct lexer *, const char *WEAVEC_ESCAPES);
typedef char *skipfn(char *p);
typedef char *boundfn(char *p WEAVEC_LIFETIMEBOUND);
typedef struct node *findfn(struct node *n WEAVEC_LIFETIMEBOUND, int key);
void change(struct node *n);

static void init(struct lexer *lx, const char *s) { lx->at = s; }
void anywhere(struct lexer *lx, const char *WEAVEC_ESCAPES s);
static void name_it(struct registry *r, const char *WEAVEC_ESCAPES s) {
  r->name = s;
}
static char *skip(char *p) {
  while (*p == ' ')
    p++;
  return p;
}
static int size(const char *s) { return (int)strlen(s); }

// The type says what the function does.
static keptfn *const kept_ok = init;
static escapesfn *const more_ok = init;
static escapesfn *const escapes_ok = anywhere;
static boundfn *const bound_ok = skip;
static int (*const size_ok)(const char *) = size;
// It says less.
// expected-error@+1 {{'init' keeps its parameter 2, and the type of the function pointer it is given to says otherwise [weavec-safe:escape]}}
static initfn *const kept_unsaid = init;
// expected-error@+1 {{'anywhere' keeps its parameter 2, and the type of the function pointer it is given to says otherwise [weavec-safe:escape]}}
static keptfn *const kept_less = anywhere;
// expected-error@+1 {{'skip' returns a pointer into its parameter 1, and the type of the function pointer it is given to says otherwise [weavec-safe:escape]}}
static skipfn *const bound_unsaid = skip;
struct ops {
  void (*name)(struct registry *, const char *);
  char *(*skip)(char *);
};
static const struct ops ops = {
// expected-error@+1 {{'name_it' keeps its parameter 2, and the type of the function pointer it is given to says otherwise [weavec-safe:escape]}}
  .name = name_it,
// expected-error@+1 {{'skip' returns a pointer into its parameter 1, and the type of the function pointer it is given to says otherwise [weavec-safe:escape]}}
  .skip = skip,
};
static int each(char *s, char *(*f)(char *)) { return *f(s); }
int gives(char *s) {
// expected-error@+1 {{'skip' returns a pointer into its parameter 1, and the type of the function pointer it is given to says otherwise [weavec-safe:escape]}}
  return each(s, skip);
}
int same(const struct ops *o) { return o->name == name_it; }

// So a call through the pointer ends, keeps and lends what the function does.
int call_ok(const char *s) {
  struct lexer lx = {0};
  kept_ok(&lx, s);
  return *lx.at;
}
int kept_freed(void) {
  char *t = strdup("abc");
  if (!t)
    return 0;
  struct lexer lx = {0};
  kept_ok(&lx, t);
  free(t);
// expected-error@+1 {{'lx.at' points into what 't' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  return *lx.at;
}
void not_borrowed(struct registry *r, const char *s,
                  void (*name)(struct registry *, const char *WEAVEC_ESCAPES)) {
// expected-error@+1 {{'s' is borrowed for this call and cannot be passed to the escaping parameter 2 of the function [weavec-safe:escape]}}
  name(r, s);
}
int returned_ok(void) {
  char *t = strdup(" a");
  if (!t)
    return 0;
  const int c = *bound_ok(t);
  free(t);
  return c;
}
int returned_freed(void) {
  char *t = strdup(" a");
  if (!t)
    return 0;
  char *p = bound_ok(t);
  free(t);
// expected-error@+1 {{'p' points into what 't' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  return *p;
}
char *returned_local(void) {
  char b[4] = " a";
// expected-error@+1 {{the address of local 'b' cannot be returned: it is gone when 'returned_local' returns [weavec-safe:escape]}}
  return bound_ok(b);
}
int returned_changed(struct node *n, findfn *find) {
  struct node *m = find(n, 1);
  change(n);
// expected-error@+1 {{'m' was taken from 'n' before the call to 'change', which may release or replace what 'n' owns [weavec-safe:stale-borrow]}}
  return m && m->name;
}
int returned_again(struct node *n, findfn *find) {
  change(n);
  struct node *m = find(n, 1);
  return m && m->name;
}
