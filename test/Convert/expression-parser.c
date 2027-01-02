// An expression parser that reports its errors; the tree is evaluated and freed.
// RUN: %convert %s
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum { N_NUM, N_VAR, N_BIN, N_NEG, N_CALL } Kind;

typedef struct Node {
  Kind kind;
  double number;
  char name[16];
  char op;
  struct Node *a, *b;
} Node;

typedef struct {
  const char *p;
  char error[64];
} Parser;

static Node *parse_expr(Parser *ps);

static void skip(Parser *ps) {
  while (isspace((unsigned char)*ps->p))
    ps->p++;
}

static void fail(Parser *ps, const char *message) {
  if (!ps->error[0])
    snprintf(ps->error, sizeof ps->error, "%s at '%.8s'", message, ps->p);
}

static void node_free(Node *n) {
  if (!n)
    return;
  node_free(n->a);
  node_free(n->b);
  free(n);
}

static Node *node(Kind kind) {
  Node *n = calloc(1, sizeof *n);
  if (n)
    n->kind = kind;
  return n;
}

static Node *binary(char op, Node *a, Node *b) {
  Node *n = a && b ? node(N_BIN) : NULL;
  if (!n) {
    node_free(a);
    node_free(b);
    return NULL;
  }
  n->op = op;
  n->a = a;
  n->b = b;
  return n;
}

static Node *parse_primary(Parser *ps) {
  skip(ps);
  if (isdigit((unsigned char)*ps->p) || *ps->p == '.') {
    char *end;
    double value = strtod(ps->p, &end);
    ps->p = end;
    Node *n = node(N_NUM);
    if (n)
      n->number = value;
    return n;
  }
  if (isalpha((unsigned char)*ps->p)) {
    Node *n = node(N_VAR);
    if (!n)
      return NULL;
    size_t i = 0;
    while (isalnum((unsigned char)*ps->p)) {
      if (i + 1 < sizeof n->name)
        n->name[i++] = *ps->p;
      ps->p++;
    }
    skip(ps);
    if (*ps->p == '(') {
      ps->p++;
      n->kind = N_CALL;
      n->a = parse_expr(ps);
      skip(ps);
      if (!n->a || *ps->p != ')') {
        fail(ps, "expected )");
        node_free(n);
        return NULL;
      }
      ps->p++;
    }
    return n;
  }
  if (*ps->p == '(') {
    ps->p++;
    Node *n = parse_expr(ps);
    skip(ps);
    if (*ps->p != ')') {
      fail(ps, "expected )");
      node_free(n);
      return NULL;
    }
    ps->p++;
    return n;
  }
  if (*ps->p == '-') {
    ps->p++;
    Node *inner = parse_primary(ps);
    if (!inner)
      return NULL;
    Node *n = node(N_NEG);
    if (!n) {
      node_free(inner);
      return NULL;
    }
    n->a = inner;
    return n;
  }
  fail(ps, "unexpected");
  return NULL;
}

static int precedence(char op) {
  switch (op) {
  case '+':
  case '-':
    return 1;
  case '*':
  case '/':
    return 2;
  default:
    return 0;
  }
}

static Node *parse_binary(Parser *ps, int min) {
  Node *left = parse_primary(ps);
  while (left) {
    skip(ps);
    char op = *ps->p;
    int prec = precedence(op);
    if (prec < min || prec == 0)
      break;
    ps->p++;
    Node *right = parse_binary(ps, prec + 1);
    left = binary(op, left, right);
  }
  return left;
}

static Node *parse_expr(Parser *ps) { return parse_binary(ps, 1); }

static double eval(const Node *n, double x) {
  switch (n->kind) {
  case N_NUM:
    return n->number;
  case N_VAR:
    return strcmp(n->name, "x") == 0 ? x : 0.0;
  case N_NEG:
    return -eval(n->a, x);
  case N_CALL: {
    double v = eval(n->a, x);
    if (strcmp(n->name, "sqrt") == 0)
      return sqrt(v);
    if (strcmp(n->name, "abs") == 0)
      return fabs(v);
    return 0.0;
  }
  case N_BIN: {
    double a = eval(n->a, x), b = eval(n->b, x);
    switch (n->op) {
    case '+':
      return a + b;
    case '-':
      return a - b;
    case '*':
      return a * b;
    default:
      return a / b;
    }
  }
  }
  return 0.0;
}

int main(void) {
  const char *inputs[] = {"1 + 2 * 3", "(1+2)*3 - -4", "sqrt(x*x + 9) / 2",
                          "2 * (3 + ", "abs(-x) - x", "7 $ 2", NULL};
  for (const char **in = inputs; *in; in++) {
    Parser ps = {.p = *in};
    Node *n = parse_expr(&ps);
    skip(&ps);
    if (n && *ps.p != '\0')
      fail(&ps, "trailing input");
    if (n && !ps.error[0])
      printf("%s = %g\n", *in, eval(n, 4.0));
    else
      printf("%s: %s\n", *in, ps.error);
    node_free(n);
  }
  return 0;
}
