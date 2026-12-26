// RFC 0043 amendment 106: a struct whose tag was just tested is copied with no
// owner where its union's owners are for other values.
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify %s
// RUN: %weavec_cc -O2 -fweavec-safe -DRUN %s -o %t && %t
// expected-note@* 0+ {{}}
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

enum type { NONE, INT, REAL, TEXT, LIST };
struct value {
  enum type type;
  union {
    long i WEAVEC_WHEN(INT);
    double d WEAVEC_WHEN(REAL);
    char *WEAVEC_OWNED s WEAVEC_WHEN(TEXT);
    struct value *WEAVEC_OWNED next WEAVEC_WHEN(LIST);
  } as WEAVEC_TAGGED_BY(type);
};

static struct value text(const char *s) {
  struct value v;
  v.type = TEXT;
  v.as.s = strdup(s);
  return v;
}
static struct value none(void) {
  struct value v;
  v.type = NONE;
  return v;
}

struct value after_ifs(const struct value *v) {
  if (v->type == LIST)
    return none();
  struct value out;
  if (v->type == TEXT)
    return text(v->as.s);
  out = *v;
  return out;
}
struct value in_a_branch(const struct value *v) {
  if (v->type != TEXT && v->type != LIST) {
    struct value out = *v;
    return out;
  }
  return none();
}
struct value otherwise(const struct value *v) {
  if (TEXT == v->type || v->type == LIST)
    return none();
  else
    return *v;
}
struct value by_case(const struct value *v) {
  switch (v->type) {
  case TEXT:
    return text(v->as.s);
  case LIST:
    break;
  case INT:
  case REAL:
    return *v;
  default:
    return *v;
  }
  return none();
}
void element(struct value *WEAVEC_COUNTED_BY(n) to, const struct value *WEAVEC_COUNTED_BY(n) from, size_t n) {
  for (size_t i = 0; i < n; i++) {
    if (from[i].type == TEXT || from[i].type == LIST)
      continue;
    to[i] = from[i];
  }
}

#ifndef RUN
struct value not_tested(const struct value *v) {
  return *v; // expected-error {{'*v' is reached through a pointer to const ('v')}}
}
struct value one_missing(const struct value *v) {
  if (v->type == TEXT)
    return text(v->as.s);
  return *v; // expected-error {{'*v' is reached through a pointer to const ('v')}}
}
struct value goes_on(const struct value *v, int *n) {
  if (v->type == TEXT || v->type == LIST)
    ++*n;
  return *v; // expected-error {{'*v' is reached through a pointer to const ('v')}}
}
struct value another(const struct value *v, const struct value *w) {
  if (w->type == TEXT || w->type == LIST)
    return none();
  return *v; // expected-error {{'*v' is reached through a pointer to const ('v')}}
}
struct value both(const struct value *v, int n) {
  if (v->type == TEXT && n)
    return none();
  if (v->type == LIST)
    return none();
  return *v; // expected-error {{'*v' is reached through a pointer to const ('v')}}
}
struct value changed(const struct value *v, const struct value *w) {
  if (v->type == TEXT || v->type == LIST)
    return none();
  v = w;
  return *v; // expected-error {{'*v' is reached through a pointer to const ('w')}}
}
struct value falls_in(const struct value *v, int *n) {
  switch (v->type) {
  case TEXT:
    ++*n;
  case INT:
    return *v; // expected-error {{'*v' is reached through a pointer to const ('v')}}
  default:
    return none();
  }
}
struct value the_rest(const struct value *v) {
  switch (v->type) {
  case TEXT:
    return none();
  default:
    return *v; // expected-error {{'*v' is reached through a pointer to const ('v')}}
  }
}
struct value jumped(const struct value *v, int n) {
  if (n)
    goto out;
  if (v->type == TEXT || v->type == LIST)
    return none();
out:
  return *v; // expected-error {{'*v' is reached through a pointer to const ('v')}}
}
struct value label_past(const struct value *v, int n) {
  switch (n) {
  case 0:
    if (v->type != TEXT && v->type != LIST)
    case 1:
      return *v; // expected-error {{'*v' is reached through a pointer to const ('v')}}
  }
  return none();
}
#endif

static void drop(struct value v) {
  if (v.type == TEXT)
    free(v.as.s);
  else if (v.type == LIST && v.as.next)
    abort();
}
int main(void) {
  struct value a = {.type = INT, .as = {.i = 7}};
  struct value t = text("text");
  struct value c = after_ifs(&t);
  struct value d = by_case(&a);
  struct value e = in_a_branch(&a), f = otherwise(&t);
  struct value to[2] = {0};
  struct value from[2] = {0};
  from[1].type = REAL;
  from[1].as.d = 2;
  element(to, from, 2);
  int good = c.type == TEXT && strcmp(c.as.s, "text") == 0 && d.type == INT &&
             d.as.i == 7 && e.type == INT && f.type == NONE &&
             to[1].type == REAL && to[1].as.d == 2;
  drop(c);
  drop(t);
  drop(d);
  drop(e);
  drop(f);
  return good ? 0 : 1;
}
