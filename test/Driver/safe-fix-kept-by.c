// RFC 0069 §3: the fixer writes WEAVEC_KEPT_BY on what a function keeps in
// another parameter's struct, on each of its declarations, and WEAVEC_ESCAPES
// on what it keeps elsewhere too; and in the types of the pointers that such
// functions are given to.
// RUN: rm -rf %t && split-file %s %t
// RUN: cd %t && %weavec fix lexer.c main.c -- | FileCheck %s
// RUN: FileCheck %s --check-prefix=HEADER < %t/lexer.h
// RUN: FileCheck %s --check-prefix=LEXER < %t/lexer.c
// RUN: cd %t && %weavec_cc lexer.c main.c -o x && ./x
// RUN: cd %t && %weavec fix hooks.c -- | FileCheck %s
// RUN: FileCheck %s --check-prefix=HOOKS < %t/hooks.c
// RUN: cd %t && %weavec_cc hooks.c -o y && ./y
// CHECK: 0 after
// HEADER: void lexer_init(struct lexer *lx, const char *WEAVEC_KEPT_BY(lx) source);
// HEADER: void parser_init(struct parser *p, const char *WEAVEC_KEPT_BY(p) source);
// HEADER: void parser_name(struct parser *p, const char *WEAVEC_ESCAPES source);
// LEXER: void lexer_init(struct lexer *lx, const char *WEAVEC_KEPT_BY(lx) source) {
// HOOKS: typedef void initfn(struct lexer *to, const char *WEAVEC_KEPT_BY(to));
// HOOKS: typedef void namefn(struct registry *r, const char *WEAVEC_ESCAPES s);
// HOOKS: char *(*skip)(char *p WEAVEC_LIFETIMEBOUND);
//--- lexer.h
#include <weavec.h>
struct lexer {
  const char *WEAVEC_BORROWED at;
};
struct parser {
  struct lexer lx;
  const char *name;
};
void lexer_init(struct lexer *lx, const char *source);
void parser_init(struct parser *p, const char *source);
void parser_name(struct parser *p, const char *source);
//--- lexer.c
#include "lexer.h"
void lexer_init(struct lexer *lx, const char *source) {
  lx->at = source;
}
void parser_init(struct parser *p, const char *source) {
  lexer_init(&p->lx, source);
}
void parser_name(struct parser *p, const char *source) {
  lexer_init(&p->lx, source);
  p->name = source;
}
//--- main.c
#include "lexer.h"
int main(void) {
  struct parser p = {0};
  parser_init(&p, "x");
  parser_name(&p, "y");
  return p.lx.at[0] != 'y';
}
//--- hooks.c
#include <weavec.h>
struct lexer {
  const char *WEAVEC_BORROWED at;
};
struct registry {
  const char *name;
};
static struct registry registry;
typedef void initfn(struct lexer *, const char *);
typedef void namefn(struct registry *r, const char *s);
static void init(struct lexer *lx, const char *s) { lx->at = s; }
static void name(struct registry *r, const char *s) { r->name = s; }
static char *skip(char *p) {
  while (*p == ' ')
    p++;
  return p;
}
struct ops {
  initfn *init;
  namefn *name;
  char *(*skip)(char *);
};
static const struct ops ops = {init, name, skip};
int main(void) {
  char t[4] = " a";
  struct lexer lx = {0};
  ops.init(&lx, "a");
  ops.name(&registry, "c");
  return *ops.skip(t) - *lx.at + *registry.name - 'c';
}
