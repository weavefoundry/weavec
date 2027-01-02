// A small language: a lexer that gives its words away, a parser that fails
// in the middle, a tree with a tagged value, which is simplified in place
// RUN: rm -rf %t && split-file %s %t
// RUN: %weavec_cc -O1 %t/lexer.c %t/main.c %t/parse.c %t/query.c -o %t/before && %t/before | FileCheck %s --check-prefix=OUT
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix . | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --input-file=%t/query.h --check-prefix=QUERY_H
// RUN: %weavec_cc -O1 -fno-weavec %t/lexer.c %t/main.c %t/parse.c %t/query.c -o %t/plain && %t/plain | FileCheck %s --check-prefix=OUT
// RUN: %weavec_cc -O1 -fweavec-safe %t/lexer.c %t/main.c %t/parse.c %t/query.c -o %t/after && %t/after | FileCheck %s --check-prefix=OUT
// FIX: errors before, 0 after
// OUT: {{^}}(name='ann' and age>3) -> (name='ann' and age>3): 1 0{{$}}
// OUT-NEXT: {{^}}(not name='bob' or not not done) -> (name!='bob' or done): 1 1{{$}}
// OUT-NEXT: {{^}}(not (age<3 or done) and age!=4) -> (not (age<3 or done) and age!=4): 1 0{{$}}
// OUT-NEXT: {{^}}name = : a value was expected at 7{{$}}
// OUT-NEXT: {{^}}(done: ')' was expected at 5{{$}}
// OUT-NEXT: {{^}}done done: nothing more was expected at 5{{$}}
// OUT-NEXT: {{^}}name = 'x: a value was expected at 7{{$}}
// OUT-NEXT: {{^}}not and -> not and: 1 1{{$}}
// QUERY_H: char *WEAVEC_OWNED text WEAVEC_WHEN(true);
// QUERY_H: query *WEAVEC_OWNED query_parse(const char *WEAVEC_ESCAPES text, error WEAVEC_OWNED_IF(!return) *e);
// QUERY_H: query *WEAVEC_OWNED query_simplify(query *WEAVEC_OWNED q);
//--- lexer.h
#ifndef LEXER_H
#define LEXER_H
#include <stddef.h>
enum token { T_END, T_NAME, T_NUMBER, T_TEXT, T_OP, T_OPEN, T_CLOSE, T_BAD };
typedef struct lexer {
  const char *text;
  size_t at, start;
  enum token token;
  char *word; /* of a name or a text */
  long number;
  char op[3];
} lexer;
void lexer_start(lexer *l, const char *text);
void lexer_next(lexer *l);
char *lexer_take(lexer *l);
void lexer_done(lexer *l);
#endif
//--- query.h
#ifndef QUERY_H
#define QUERY_H
#include <stdbool.h>
#include <stddef.h>
/* A small filter language: name = 'x' and (age > 3 or not done) */
enum kind { Q_AND, Q_OR, Q_NOT, Q_COMPARE, Q_FLAG };
enum op { OP_EQ, OP_NE, OP_LT, OP_GT };
typedef struct value {
  bool is_text;
  union {
    long number;
    char *text;
  } u;
} value;
typedef struct query {
  enum kind kind;
  struct query *left, *right;
  char *field;
  enum op op;
  value with;
} query;
typedef struct error {
  size_t at;
  char *message;
} error;
query *query_parse(const char *text, error *e);
void query_free(query *q);
query *query_simplify(query *q);
char *query_text(const query *q);
typedef struct column {
  const char *name;
  value value;
} column;
bool query_matches(const query *q, const column *row, size_t n);
#endif
//--- lexer.c
#include "lexer.h"
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
static char *copy(const char *from, size_t n) {
  char *to = malloc(n + 1);
  if (!to)
    abort();
  memcpy(to, from, n);
  to[n] = 0;
  return to;
}
void lexer_start(lexer *l, const char *text) {
  memset(l, 0, sizeof *l);
  l->text = text;
  lexer_next(l);
}
void lexer_next(lexer *l) {
  free(l->word);
  l->word = NULL;
  const char *t = l->text;
  while (isspace((unsigned char)t[l->at]))
    l->at++;
  l->start = l->at;
  char c = t[l->at];
  if (!c) {
    l->token = T_END;
  } else if (isalpha((unsigned char)c)) {
    while (isalnum((unsigned char)t[l->at]) || t[l->at] == '_')
      l->at++;
    l->word = copy(t + l->start, l->at - l->start);
    l->token = T_NAME;
  } else if (isdigit((unsigned char)c)) {
    char *end;
    l->number = strtol(t + l->at, &end, 10);
    l->at = (size_t)(end - t);
    l->token = T_NUMBER;
  } else if (c == '\'') {
    const char *end = strchr(t + l->at + 1, '\'');
    if (!end) {
      l->token = T_BAD;
      return;
    }
    l->word = copy(t + l->at + 1, (size_t)(end - t) - l->at - 1);
    l->at = (size_t)(end - t) + 1;
    l->token = T_TEXT;
  } else if (c == '(' || c == ')') {
    l->at++;
    l->token = c == '(' ? T_OPEN : T_CLOSE;
  } else if (strchr("=!<>", c)) {
    l->op[0] = c;
    l->op[1] = 0;
    l->at++;
    if (c == '!' && t[l->at] == '=') {
      l->op[1] = '=';
      l->op[2] = 0;
      l->at++;
    }
    l->token = T_OP;
  } else {
    l->token = T_BAD;
  }
}
char *lexer_take(lexer *l) {
  char *word = l->word;
  l->word = NULL;
  return word;
}
void lexer_done(lexer *l) {
  free(l->word);
  l->word = NULL;
}
//--- main.c
#include "query.h"
#include <stdio.h>
#include <stdlib.h>
static void run(const char *text) {
  static char ann[] = "ann", bob[] = "bob";
  const column rows[][3] = {
      {{"name", {true, {.text = ann}}},
       {"age", {false, {.number = 7}}},
       {"done", {false, {.number = 0}}}},
      {{"name", {true, {.text = bob}}},
       {"age", {false, {.number = 2}}},
       {"done", {false, {.number = 1}}}},
  };
  error e;
  query *q = query_parse(text, &e);
  if (!q) {
    printf("%s: %s at %zu\n", text, e.message, e.at);
    free(e.message);
    return;
  }
  char *before = query_text(q);
  q = query_simplify(q);
  char *after = query_text(q);
  printf("%s -> %s:", before, after);
  for (size_t i = 0; i < sizeof rows / sizeof *rows; i++)
    printf(" %d", query_matches(q, rows[i], 3));
  printf("\n");
  free(before);
  free(after);
  query_free(q);
}
int main(void) {
  run("name = 'ann' and age > 3");
  run("not (name = 'bob') or not not done");
  run("not (age < 3 or done) and age != 4");
  run("name = ");
  run("(done");
  run("done done");
  run("name = 'x");
  run("not and");
  return 0;
}
//--- parse.c
#include "lexer.h"
#include "query.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef struct parser {
  lexer lex;
  error *error;
} parser;
static void fail(parser *p, const char *message) {
  if (p->error->message)
    return;
  p->error->at = p->lex.start;
  p->error->message = strdup(message);
}
static query *node(enum kind kind, query *left, query *right) {
  query *q = calloc(1, sizeof *q);
  if (!q)
    abort();
  q->kind = kind;
  q->left = left;
  q->right = right;
  return q;
}
static query *parse_or(parser *p);
static bool word(const parser *p, const char *w) {
  return p->lex.token == T_NAME && strcmp(p->lex.word, w) == 0;
}
static query *parse_compare(parser *p) {
  query *q = node(Q_FLAG, NULL, NULL);
  q->field = lexer_take(&p->lex);
  lexer_next(&p->lex);
  if (p->lex.token != T_OP)
    return q;
  q->kind = Q_COMPARE;
  if (strcmp(p->lex.op, "=") == 0)
    q->op = OP_EQ;
  else if (strcmp(p->lex.op, "!=") == 0)
    q->op = OP_NE;
  else
    q->op = p->lex.op[0] == '<' ? OP_LT : OP_GT;
  lexer_next(&p->lex);
  if (p->lex.token == T_NUMBER) {
    q->with.u.number = p->lex.number;
  } else if (p->lex.token == T_TEXT) {
    q->with.is_text = true;
    q->with.u.text = lexer_take(&p->lex);
  } else {
    fail(p, "a value was expected");
    query_free(q);
    return NULL;
  }
  lexer_next(&p->lex);
  return q;
}
static query *parse_one(parser *p) {
  if (word(p, "not")) {
    lexer_next(&p->lex);
    query *of = parse_one(p);
    return of ? node(Q_NOT, of, NULL) : NULL;
  }
  if (p->lex.token == T_OPEN) {
    lexer_next(&p->lex);
    query *inside = parse_or(p);
    if (inside && p->lex.token != T_CLOSE) {
      fail(p, "')' was expected");
      query_free(inside);
      return NULL;
    }
    if (inside)
      lexer_next(&p->lex);
    return inside;
  }
  if (p->lex.token != T_NAME) {
    fail(p, "a name was expected");
    return NULL;
  }
  return parse_compare(p);
}
static query *parse_and(parser *p) {
  query *left = parse_one(p);
  while (left && word(p, "and")) {
    lexer_next(&p->lex);
    query *right = parse_one(p);
    if (!right) {
      query_free(left);
      return NULL;
    }
    left = node(Q_AND, left, right);
  }
  return left;
}
static query *parse_or(parser *p) {
  query *left = parse_and(p);
  while (left && word(p, "or")) {
    lexer_next(&p->lex);
    query *right = parse_and(p);
    if (!right) {
      query_free(left);
      return NULL;
    }
    left = node(Q_OR, left, right);
  }
  return left;
}
query *query_parse(const char *text, error *e) {
  e->at = 0;
  e->message = NULL;
  parser p = {.error = e};
  lexer_start(&p.lex, text);
  query *q = parse_or(&p);
  if (q && p.lex.token != T_END) {
    fail(&p, "nothing more was expected");
    query_free(q);
    q = NULL;
  }
  lexer_done(&p.lex);
  return q;
}
//--- query.c
#include "query.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
void query_free(query *q) {
  if (!q)
    return;
  query_free(q->left);
  query_free(q->right);
  free(q->field);
  if (q->with.is_text)
    free(q->with.u.text);
  free(q);
}
/* not not x is x; not (a = b) is a != b */
query *query_simplify(query *q) {
  if (!q)
    return NULL;
  q->left = query_simplify(q->left);
  q->right = query_simplify(q->right);
  if (q->kind != Q_NOT)
    return q;
  query *of = q->left;
  if (of->kind == Q_NOT) {
    query *inner = of->left;
    of->left = NULL;
    query_free(q);
    return inner;
  }
  if (of->kind == Q_COMPARE && (of->op == OP_EQ || of->op == OP_NE)) {
    of->op = of->op == OP_EQ ? OP_NE : OP_EQ;
    q->left = NULL;
    query_free(q);
    return of;
  }
  return q;
}
typedef struct buffer {
  char *text;
  size_t n, room;
} buffer;
static void add(buffer *b, const char *text) {
  size_t n = strlen(text);
  if (b->n + n + 1 > b->room) {
    size_t room = (b->n + n + 1) * 2;
    char *more = realloc(b->text, room);
    if (!more)
      abort();
    b->text = more;
    b->room = room;
  }
  memcpy(b->text + b->n, text, n + 1);
  b->n += n;
}
static void write(buffer *b, const query *q) {
  static const char *const ops[] = {"=", "!=", "<", ">"};
  char number[32];
  switch (q->kind) {
  case Q_AND:
  case Q_OR:
    add(b, "(");
    write(b, q->left);
    add(b, q->kind == Q_AND ? " and " : " or ");
    write(b, q->right);
    add(b, ")");
    break;
  case Q_NOT:
    add(b, "not ");
    write(b, q->left);
    break;
  case Q_COMPARE:
    add(b, q->field);
    add(b, ops[q->op]);
    if (q->with.is_text) {
      add(b, "'");
      add(b, q->with.u.text);
      add(b, "'");
    } else {
      snprintf(number, sizeof number, "%ld", q->with.u.number);
      add(b, number);
    }
    break;
  case Q_FLAG:
    add(b, q->field);
    break;
  }
}
char *query_text(const query *q) {
  buffer b = {0};
  write(&b, q);
  return b.text;
}
static const value *lookup(const column *row, size_t n, const char *name) {
  for (size_t i = 0; i < n; i++)
    if (strcmp(row[i].name, name) == 0)
      return &row[i].value;
  return NULL;
}
bool query_matches(const query *q, const column *row, size_t n) {
  const value *v;
  long order;
  switch (q->kind) {
  case Q_AND:
    return query_matches(q->left, row, n) && query_matches(q->right, row, n);
  case Q_OR:
    return query_matches(q->left, row, n) || query_matches(q->right, row, n);
  case Q_NOT:
    return !query_matches(q->left, row, n);
  case Q_FLAG:
    v = lookup(row, n, q->field);
    return v && (v->is_text ? v->u.text[0] != 0 : v->u.number != 0);
  case Q_COMPARE:
    v = lookup(row, n, q->field);
    if (!v || v->is_text != q->with.is_text)
      return false;
    order = v->is_text ? strcmp(v->u.text, q->with.u.text)
                       : v->u.number - q->with.u.number;
    switch (q->op) {
    case OP_EQ:
      return order == 0;
    case OP_NE:
      return order != 0;
    case OP_LT:
      return order < 0;
    case OP_GT:
      return order > 0;
    }
  }
  return false;
}
