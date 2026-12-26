// An interpreter: a lexer, a tree and its evaluation.
// RUN: %convert %s
#include <ctype.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* A tiny language: let, while, print, arithmetic; a tree-walking interpreter. */
typedef enum { N_NUM, N_VAR, N_BIN, N_LET, N_PRINT, N_WHILE, N_BLOCK } NodeKind;

typedef struct Node Node;
struct Node {
  NodeKind kind;
  double num;
  char *name;
  char op;
  Node *a, *b;
  Node **items;
  size_t nitems, cap;
};

typedef struct {
  const char *src;
  size_t pos;
  char err[64];
} Parser;

typedef struct Env {
  char *name;
  double value;
  struct Env *next;
} Env;

static void *xcalloc(size_t n, size_t size) {
  void *p = calloc(n, size);
  if (!p) {
    fprintf(stderr, "out of memory\n");
    exit(1);
  }
  return p;
}

static Node *node_new(NodeKind kind) {
  Node *n = xcalloc(1, sizeof *n);
  n->kind = kind;
  return n;
}

static void node_free(Node *n) {
  if (!n) return;
  node_free(n->a);
  node_free(n->b);
  for (size_t i = 0; i < n->nitems; i++) node_free(n->items[i]);
  free(n->items);
  free(n->name);
  free(n);
}

static void fail(Parser *p, const char *fmt, ...) {
  va_list ap;
  if (p->err[0]) return;
  va_start(ap, fmt);
  vsnprintf(p->err, sizeof p->err, fmt, ap);
  va_end(ap);
}

static void skip(Parser *p) {
  while (isspace((unsigned char)p->src[p->pos])) p->pos++;
}

static bool accept(Parser *p, const char *word) {
  skip(p);
  size_t n = strlen(word);
  if (strncmp(p->src + p->pos, word, n) != 0) return false;
  if (isalpha((unsigned char)word[0]) && isalnum((unsigned char)p->src[p->pos + n]))
    return false;
  p->pos += n;
  return true;
}

static char *ident(Parser *p) {
  skip(p);
  size_t start = p->pos;
  while (isalnum((unsigned char)p->src[p->pos])) p->pos++;
  if (p->pos == start) {
    fail(p, "expected a name at %zu", start);
    return NULL;
  }
  return strndup(p->src + start, p->pos - start);
}

static Node *expr(Parser *p, int prec);

static Node *primary(Parser *p) {
  skip(p);
  if (accept(p, "(")) {
    Node *n = expr(p, 0);
    if (!accept(p, ")")) fail(p, "expected )");
    return n;
  }
  char c = p->src[p->pos];
  if (isdigit((unsigned char)c)) {
    char *end;
    Node *n = node_new(N_NUM);
    n->num = strtod(p->src + p->pos, &end);
    p->pos = (size_t)(end - p->src);
    return n;
  }
  Node *n = node_new(N_VAR);
  n->name = ident(p);
  return n;
}

static int prec_of(char c) {
  switch (c) {
  case '<': return 1;
  case '+': case '-': return 2;
  case '*': case '/': return 3;
  default: return 0;
  }
}

static Node *expr(Parser *p, int prec) {
  Node *left = primary(p);
  for (;;) {
    skip(p);
    char op = p->src[p->pos];
    int q = prec_of(op);
    if (q == 0 || q <= prec) return left;
    p->pos++;
    Node *n = node_new(N_BIN);
    n->op = op;
    n->a = left;
    n->b = expr(p, q);
    left = n;
  }
}

static void block_add(Node *block, Node *item) {
  if (block->nitems == block->cap) {
    size_t cap = block->cap ? block->cap * 2 : 4;
    Node **items = realloc(block->items, cap * sizeof *items);
    if (!items) exit(1);
    block->items = items;
    block->cap = cap;
  }
  block->items[block->nitems++] = item;
}

static Node *statement(Parser *p);

static Node *block(Parser *p, bool top) {
  Node *b = node_new(N_BLOCK);
  while (!p->err[0]) {
    skip(p);
    if (top ? p->src[p->pos] == '\0' : accept(p, "}")) break;
    if (p->src[p->pos] == '\0') {
      fail(p, "expected }");
      break;
    }
    block_add(b, statement(p));
  }
  return b;
}

static Node *statement(Parser *p) {
  Node *n;
  if (accept(p, "let")) {
    n = node_new(N_LET);
    n->name = ident(p);
    if (!accept(p, "=")) fail(p, "expected =");
    n->a = expr(p, 0);
  } else if (accept(p, "print")) {
    n = node_new(N_PRINT);
    n->a = expr(p, 0);
  } else if (accept(p, "while")) {
    n = node_new(N_WHILE);
    n->a = expr(p, 0);
    if (!accept(p, "{")) fail(p, "expected {");
    n->b = block(p, false);
    return n;
  } else {
    n = expr(p, 0);
  }
  if (!accept(p, ";")) fail(p, "expected ; at %zu", p->pos);
  return n;
}

static double *env_find(Env *env, const char *name) {
  for (; env; env = env->next)
    if (strcmp(env->name, name) == 0) return &env->value;
  return NULL;
}

static void env_set(Env **env, const char *name, double value) {
  double *at = env_find(*env, name);
  if (at) {
    *at = value;
    return;
  }
  Env *e = xcalloc(1, sizeof *e);
  e->name = strdup(name);
  e->value = value;
  e->next = *env;
  *env = e;
}

static double eval(const Node *n, Env **env) {
  switch (n->kind) {
  case N_NUM: return n->num;
  case N_VAR: {
    double *v = env_find(*env, n->name ? n->name : "");
    return v ? *v : 0;
  }
  case N_BIN: {
    double a = eval(n->a, env), b = eval(n->b, env);
    switch (n->op) {
    case '+': return a + b;
    case '-': return a - b;
    case '*': return a * b;
    case '/': return b != 0 ? a / b : 0;
    default: return a < b;
    }
  }
  case N_LET: {
    double v = eval(n->a, env);
    env_set(env, n->name, v);
    return v;
  }
  case N_PRINT: {
    double v = eval(n->a, env);
    printf("%g\n", v);
    return v;
  }
  case N_WHILE:
    while (eval(n->a, env) != 0) eval(n->b, env);
    return 0;
  case N_BLOCK: {
    double last = 0;
    for (size_t i = 0; i < n->nitems; i++) last = eval(n->items[i], env);
    return last;
  }
  }
  return 0;
}

static void env_free(Env *env) {
  while (env) {
    Env *next = env->next;
    free(env->name);
    free(env);
    env = next;
  }
}

static int run(const char *src) {
  Parser p = {.src = src};
  Node *prog = block(&p, true);
  int rc = 0;
  if (p.err[0]) {
    printf("error: %s\n", p.err);
    rc = 1;
  } else {
    Env *env = NULL;
    eval(prog, &env);
    env_free(env);
  }
  node_free(prog);
  return rc;
}

int main(void) {
  run("let i = 0; let s = 0; while i < 5 { let s = s + i * i; let i = i + 1; } print s; print (1 + 2) * 3 - 4 / 2;");
  run("let = 3;");
  run("while 1 { print 1;");
  return 0;
}
