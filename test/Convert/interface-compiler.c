// An interface description that is parsed into types, services and methods,
// and printed as C.
// RUN: %convert %s
#include <ctype.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct type type;
typedef struct field {
  struct field *next;
  char *name;
  type *of;
} field;
struct type {
  type *next;
  enum { T_BASE, T_STRUCT, T_LIST, T_NAMED } kind;
  char *name;
  union {
    field *fields;
    type *item;
    type *target;
  };
};
typedef struct method {
  struct method *next;
  char *name;
  field *params;
  type *result;
} method;
typedef struct service {
  struct service *next;
  char *name;
  method *methods;
} service;
typedef struct module {
  type *types;
  service *services;
  char error[64];
} module;
typedef struct lexer {
  const char *at;
  char word[24];
  int line;
} lexer;

static void *zalloc(size_t n) {
  void *p = calloc(1, n);
  if (!p)
    abort();
  return p;
}
static void fail(module *m, const lexer *lx, const char *fmt, ...) {
  if (m->error[0])
    return;
  int n = snprintf(m->error, sizeof m->error, "line %d: ", lx->line);
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(m->error + n, sizeof m->error - (size_t)n, fmt, ap);
  va_end(ap);
}
static void next(lexer *lx) {
  while (isspace((unsigned char)*lx->at))
    lx->line += *lx->at++ == '\n';
  size_t n = 0;
  while (isalnum((unsigned char)*lx->at) || *lx->at == '_') {
    if (n + 1 < sizeof lx->word)
      lx->word[n++] = *lx->at;
    lx->at++;
  }
  if (n == 0 && *lx->at)
    lx->word[n++] = *lx->at++;
  lx->word[n] = 0;
}
static bool is(lexer *lx, const char *word) {
  return strcmp(lx->word, word) == 0;
}
static bool eat(lexer *lx, const char *word) {
  if (!is(lx, word))
    return false;
  next(lx);
  return true;
}
static char *name(module *m, lexer *lx) {
  if (!isalpha((unsigned char)lx->word[0])) {
    fail(m, lx, "expected a name, not '%s'", lx->word);
    return strdup("?");
  }
  char *s = strdup(lx->word);
  next(lx);
  return s;
}
static void expect(module *m, lexer *lx, const char *word) {
  if (!eat(lx, word))
    fail(m, lx, "expected '%s', not '%s'", word, lx->word);
}
static void fields_free(field *f);
static void type_free(type *t) {
  if (!t)
    return;
  switch (t->kind) {
  case T_STRUCT:
    fields_free(t->fields);
    break;
  case T_LIST:
    type_free(t->item);
    break;
  case T_BASE:
  case T_NAMED:
    break;
  }
  free(t->name);
  free(t);
}
static void fields_free(field *f) {
  while (f) {
    field *after = f->next;
    type_free(f->of);
    free(f->name);
    free(f);
    f = after;
  }
}
static type *parse_type(module *m, lexer *lx) {
  type *t = zalloc(sizeof *t);
  if (eat(lx, "list")) {
    t->kind = T_LIST;
    expect(m, lx, "<");
    t->item = parse_type(m, lx);
    expect(m, lx, ">");
    return t;
  }
  if (is(lx, "int") || is(lx, "text") || is(lx, "bool")) {
    t->kind = T_BASE;
    t->name = strdup(lx->word);
    next(lx);
    return t;
  }
  t->kind = T_NAMED;
  t->name = name(m, lx);
  return t;
}
static field *parse_fields(module *m, lexer *lx, const char *end) {
  field *first = NULL, **last = &first;
  while (!is(lx, end) && lx->word[0] && !m->error[0]) {
    field *f = zalloc(sizeof *f);
    f->of = parse_type(m, lx);
    f->name = name(m, lx);
    *last = f;
    last = &f->next;
    if (!eat(lx, ";") && !eat(lx, ","))
      break;
  }
  expect(m, lx, end);
  return first;
}
static void parse_service(module *m, lexer *lx) {
  service *s = zalloc(sizeof *s);
  s->name = name(m, lx);
  s->next = m->services;
  m->services = s;
  expect(m, lx, "{");
  while (!is(lx, "}") && lx->word[0] && !m->error[0]) {
    method *d = zalloc(sizeof *d);
    d->next = s->methods;
    s->methods = d;
    d->result = parse_type(m, lx);
    d->name = name(m, lx);
    expect(m, lx, "(");
    d->params = parse_fields(m, lx, ")");
    expect(m, lx, ";");
  }
  expect(m, lx, "}");
  /* They were put in front: turn them around. */
  method *back = NULL;
  for (method *d = s->methods; d;) {
    method *after = d->next;
    d->next = back;
    back = d;
    d = after;
  }
  s->methods = back;
}
static type *find(const module *m, const char *n) {
  for (type *t = m->types; t; t = t->next)
    if (strcmp(t->name, n) == 0)
      return t;
  return NULL;
}
static void resolve(module *m, const lexer *lx, type *t) {
  if (t->kind == T_LIST) {
    resolve(m, lx, t->item);
  } else if (t->kind == T_NAMED) {
    t->target = find(m, t->name);
    if (!t->target)
      fail(m, lx, "no type '%s'", t->name);
  }
}
static bool parse(module *m, const char *text) {
  lexer lx = {.at = text, .line = 1};
  next(&lx);
  while (lx.word[0] && !m->error[0]) {
    if (eat(&lx, "struct")) {
      type *t = zalloc(sizeof *t);
      t->kind = T_STRUCT;
      t->name = name(m, &lx);
      if (find(m, t->name))
        fail(m, &lx, "'%s' is defined twice", t->name);
      expect(m, &lx, "{");
      t->fields = parse_fields(m, &lx, "}");
      type **at = &m->types;
      while (*at)
        at = &(*at)->next;
      *at = t;
    } else if (eat(&lx, "service")) {
      parse_service(m, &lx);
    } else {
      fail(m, &lx, "what is '%s'?", lx.word);
    }
  }
  for (type *t = m->types; t; t = t->next)
    for (field *f = t->fields; f; f = f->next)
      resolve(m, &lx, f->of);
  for (service *s = m->services; s; s = s->next)
    for (method *d = s->methods; d; d = d->next) {
      resolve(m, &lx, d->result);
      for (field *f = d->params; f; f = f->next)
        resolve(m, &lx, f->of);
    }
  return !m->error[0];
}
static void print_type(const type *t) {
  if (t->kind == T_LIST) {
    printf("struct { size_t n; ");
    print_type(t->item);
    printf(" *at; }");
  } else if (t->kind == T_NAMED) {
    printf("struct %s", t->target ? t->target->name : "?");
  } else {
    printf("%s", strcmp(t->name, "text") == 0 ? "char *" : t->name);
  }
}
static void print(const module *m) {
  for (const type *t = m->types; t; t = t->next) {
    printf("struct %s {\n", t->name);
    for (const field *f = t->fields; f; f = f->next) {
      printf("  ");
      print_type(f->of);
      printf(" %s;\n", f->name);
    }
    printf("};\n");
  }
  for (const service *s = m->services; s; s = s->next)
    for (const method *d = s->methods; d; d = d->next) {
      print_type(d->result);
      printf(" %s_%s(", s->name, d->name);
      for (const field *f = d->params; f; f = f->next) {
        print_type(f->of);
        printf(" %s%s", f->name, f->next ? ", " : "");
      }
      printf(");\n");
    }
}
static void module_free(module *m) {
  while (m->types) {
    type *t = m->types;
    m->types = t->next;
    type_free(t);
  }
  while (m->services) {
    service *s = m->services;
    m->services = s->next;
    while (s->methods) {
      method *d = s->methods;
      s->methods = d->next;
      fields_free(d->params);
      type_free(d->result);
      free(d->name);
      free(d);
    }
    free(s->name);
    free(s);
  }
}

int main(void) {
  static const char *const texts[] = {
      "struct point { int x; int y }\nstruct path { text name; list<point> at; "
      "}\n"
      "service draw {\n  bool line(point from, point to);\n  path find(text "
      "name);\n}\n",
      "struct a { b other; }\nservice s { int f(c x); }",
      "struct a { int x }\nstruct a { int y }",
      "service s {\n int f(int a\n}",
      "bogus",
  };
  for (size_t i = 0; i < sizeof texts / sizeof *texts; i++) {
    module m = {0};
    if (parse(&m, texts[i]))
      print(&m);
    else
      printf("%s\n", m.error);
    module_free(&m);
  }
  return 0;
}
