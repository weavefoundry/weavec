#include "ast.h"
#include <stdlib.h>
#include <string.h>

static struct node *node_new(enum node_kind kind, int line)
{
    struct node *n = calloc(1, sizeof *n);
    if (n) {
        n->kind = kind;
        n->line = line;
    }
    return n;
}

struct node *node_num(double v, int line)
{
    struct node *n = node_new(NODE_NUM, line);
    if (n)
        n->u.number = v;
    return n;
}

struct node *node_var(const char *s, size_t len, int line)
{
    struct node *n = node_new(NODE_VAR, line);
    if (!n)
        return NULL;
    n->u.name = strndup(s, len);
    if (!n->u.name) {
        free(n);
        return NULL;
    }
    return n;
}

struct node *node_bin(char op, struct node *left, struct node *right, int line)
{
    struct node *n = left && right ? node_new(NODE_BIN, line) : NULL;
    if (!n) {
        node_free(left);
        node_free(right);
        return NULL;
    }
    n->u.bin.op = op;
    n->u.bin.left = left;
    n->u.bin.right = right;
    return n;
}

struct node *node_neg(struct node *operand, int line)
{
    if (!operand)
        return NULL;
    struct node *n = node_new(NODE_NEG, line);
    if (!n) {
        node_free(operand);
        return NULL;
    }
    n->u.operand = operand;
    return n;
}

struct node *node_call(char *callee, struct node **args, size_t nargs, int line)
{
    struct node *n = node_new(NODE_CALL, line);
    if (!n) {
        for (size_t i = 0; i < nargs; i++)
            node_free(args[i]);
        free(args);
        free(callee);
        return NULL;
    }
    n->u.call.callee = callee;
    n->u.call.args = args;
    n->u.call.nargs = nargs;
    return n;
}

struct node *node_let(char *target, struct node *value, int line)
{
    struct node *n = value ? node_new(NODE_LET, line) : NULL;
    if (!n) {
        free(target);
        node_free(value);
        return NULL;
    }
    n->u.let.target = target;
    n->u.let.value = value;
    return n;
}

void node_free(struct node *n)
{
    if (!n)
        return;
    switch (n->kind) {
    case NODE_NUM:
        break;
    case NODE_VAR:
        free(n->u.name);
        break;
    case NODE_BIN:
        node_free(n->u.bin.left);
        node_free(n->u.bin.right);
        break;
    case NODE_NEG:
        node_free(n->u.operand);
        break;
    case NODE_CALL:
        for (size_t i = 0; i < n->u.call.nargs; i++)
            node_free(n->u.call.args[i]);
        free(n->u.call.args);
        free(n->u.call.callee);
        break;
    case NODE_LET:
        free(n->u.let.target);
        node_free(n->u.let.value);
        break;
    }
    free(n);
}

void node_print(const struct node *n, FILE *out)
{
    switch (n->kind) {
    case NODE_NUM:
        fprintf(out, "%g", n->u.number);
        break;
    case NODE_VAR:
        fputs(n->u.name, out);
        break;
    case NODE_BIN:
        fprintf(out, "(%c ", n->u.bin.op);
        node_print(n->u.bin.left, out);
        fputc(' ', out);
        node_print(n->u.bin.right, out);
        fputc(')', out);
        break;
    case NODE_NEG:
        fputs("(- ", out);
        node_print(n->u.operand, out);
        fputc(')', out);
        break;
    case NODE_CALL:
        fprintf(out, "(%s", n->u.call.callee);
        for (size_t i = 0; i < n->u.call.nargs; i++) {
            fputc(' ', out);
            node_print(n->u.call.args[i], out);
        }
        fputc(')', out);
        break;
    case NODE_LET:
        fprintf(out, "(let %s ", n->u.let.target);
        node_print(n->u.let.value, out);
        fputc(')', out);
        break;
    }
}

/* Folds constants: returns the node to use in place of n. */
struct node *node_fold(struct node *n)
{
    if (!n)
        return NULL;
    if (n->kind == NODE_NEG) {
        n->u.operand = node_fold(n->u.operand);
        if (n->u.operand->kind == NODE_NUM) {
            struct node *inner = n->u.operand;
            inner->u.number = -inner->u.number;
            free(n);
            return inner;
        }
    } else if (n->kind == NODE_BIN) {
        n->u.bin.left = node_fold(n->u.bin.left);
        n->u.bin.right = node_fold(n->u.bin.right);
        struct node *l = n->u.bin.left, *r = n->u.bin.right;
        if (l->kind == NODE_NUM && r->kind == NODE_NUM) {
            double v;
            switch (n->u.bin.op) {
            case '+': v = l->u.number + r->u.number; break;
            case '-': v = l->u.number - r->u.number; break;
            case '*': v = l->u.number * r->u.number; break;
            default: return n;
            }
            int line = n->line;
            node_free(n);
            return node_num(v, line);
        }
    } else if (n->kind == NODE_LET) {
        n->u.let.value = node_fold(n->u.let.value);
    }
    return n;
}
