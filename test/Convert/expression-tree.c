// An expression parsed into a tree, folded and evaluated.
// RUN: %convert %s
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum { N_NUM, N_VAR, N_BIN, N_NEG } kind;
typedef struct node node;
struct node {
  kind kind;
  double num;
  char *name;
  char op;
  node *lhs, *rhs;
};

static node *new_node(kind k) {
  node *n = calloc(1, sizeof(node));
  if (!n) {
    fprintf(stderr, "out of memory\n");
    exit(1);
  }
  n->kind = k;
  return n;
}

static void free_node(node *n) {
  if (!n) return;
  free_node(n->lhs);
  free_node(n->rhs);
  free(n->name);
  free(n);
}

typedef struct { const char *src; size_t pos; char err[64]; } parser;

static void skip_ws(parser *p) { while (isspace((unsigned char)p->src[p->pos])) p->pos++; }
static char peek(parser *p) { skip_ws(p); return p->src[p->pos]; }

static node *parse_expr(parser *p);

static node *parse_primary(parser *p) {
  char c = peek(p);
  if (isdigit((unsigned char)c)) {
    char *end;
    node *n = new_node(N_NUM);
    n->num = strtod(p->src + p->pos, &end);
    p->pos = (size_t)(end - p->src);
    return n;
  }
  if (isalpha((unsigned char)c)) {
    size_t start = p->pos;
    while (isalnum((unsigned char)p->src[p->pos])) p->pos++;
    node *n = new_node(N_VAR);
    n->name = strndup(p->src + start, p->pos - start);
    return n;
  }
  if (c == '(') {
    p->pos++;
    node *n = parse_expr(p);
    if (!n) return NULL;
    if (peek(p) != ')') {
      snprintf(p->err, sizeof(p->err), "expected ')' at %zu", p->pos);
      free_node(n);
      return NULL;
    }
    p->pos++;
    return n;
  }
  if (c == '-') {
    p->pos++;
    node *operand = parse_primary(p);
    if (!operand) return NULL;
    node *n = new_node(N_NEG);
    n->lhs = operand;
    return n;
  }
  snprintf(p->err, sizeof(p->err), "unexpected '%c' at %zu", c ? c : '$', p->pos);
  return NULL;
}

static node *parse_term(parser *p) {
  node *left = parse_primary(p);
  if (!left) return NULL;
  for (;;) {
    char c = peek(p);
    if (c != '*' && c != '/') return left;
    p->pos++;
    node *right = parse_primary(p);
    if (!right) {
      free_node(left);
      return NULL;
    }
    node *bin = new_node(N_BIN);
    bin->op = c;
    bin->lhs = left;
    bin->rhs = right;
    left = bin;
  }
}

static node *parse_expr(parser *p) {
  node *left = parse_term(p);
  while (left && (peek(p) == '+' || peek(p) == '-')) {
    char op = p->src[p->pos++];
    node *right = parse_term(p);
    if (!right) {
      free_node(left);
      return NULL;
    }
    node *bin = new_node(N_BIN);
    bin->op = op;
    bin->lhs = left;
    bin->rhs = right;
    left = bin;
  }
  return left;
}

static double eval(const node *n, double x) {
  switch (n->kind) {
  case N_NUM: return n->num;
  case N_VAR: return strcmp(n->name, "x") == 0 ? x : 0;
  case N_NEG: return -eval(n->lhs, x);
  case N_BIN: {
    double a = eval(n->lhs, x), b = eval(n->rhs, x);
    switch (n->op) {
    case '+': return a + b;
    case '-': return a - b;
    case '*': return a * b;
    default: return b != 0 ? a / b : 0;
    }
  }
  }
  return 0;
}

/* constant folding: replaces the children in place */
static node *fold(node *n) {
  if (!n) return NULL;
  n->lhs = fold(n->lhs);
  n->rhs = fold(n->rhs);
  if (n->kind == N_BIN && n->lhs->kind == N_NUM && n->rhs->kind == N_NUM) {
    node *r = new_node(N_NUM);
    r->num = eval(n, 0);
    free_node(n);
    return r;
  }
  if (n->kind == N_BIN && n->op == '*' && n->lhs->kind == N_NUM && n->lhs->num == 1) {
    node *keep = n->rhs;
    n->rhs = NULL;
    free_node(n);
    return keep;
  }
  return n;
}

static int count(const node *n) { return n ? 1 + count(n->lhs) + count(n->rhs) : 0; }

int main(void) {
  const char *inputs[] = {"1 + 2 * 3", "(x + 1) * (x - 1)", "1 * x + 2 * 4", "2 * (3 + ", "-x * -2", "3 $ 4"};
  for (size_t i = 0; i < sizeof(inputs) / sizeof(inputs[0]); i++) {
    parser p = {.src = inputs[i]};
    node *root = parse_expr(&p);
    if (!root) {
      printf("%s: %s\n", inputs[i], p.err);
      continue;
    }
    int before = count(root);
    root = fold(root);
    printf("%s = %g (%d -> %d nodes)\n", inputs[i], eval(root, 5), before, count(root));
    free_node(root);
  }
  return 0;
}
