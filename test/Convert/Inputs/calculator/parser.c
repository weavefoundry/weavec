#include "parser.h"
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

static struct node *expression(struct parser *p, int min);

static void *fail(struct parser *p, const char *fmt, ...)
{
    if (!p->error[0]) {
        va_list ap;
        va_start(ap, fmt);
        int n = snprintf(p->error, sizeof p->error, "line %d: ", p->lx.tok.line);
        vsnprintf(p->error + n, sizeof p->error - (size_t)n, fmt, ap);
        va_end(ap);
    }
    return NULL;
}

static struct node *call(struct parser *p, char *callee, int line)
{
    struct node **args = NULL;
    size_t n = 0, cap = 0;
    lexer_next(&p->lx);
    while (p->lx.tok.kind != TOK_RPAREN) {
        struct node *arg = expression(p, 0);
        if (!arg)
            goto error;
        if (n == cap) {
            size_t want = cap ? cap * 2 : 2;
            struct node **grown = realloc(args, want * sizeof *grown);
            if (!grown) {
                node_free(arg);
                goto error;
            }
            args = grown;
            cap = want;
        }
        args[n++] = arg;
        if (p->lx.tok.kind == TOK_COMMA)
            lexer_next(&p->lx);
        else if (p->lx.tok.kind != TOK_RPAREN) {
            fail(p, "expected ',' or ')' but found %s", token_name(p->lx.tok.kind));
            goto error;
        }
    }
    lexer_next(&p->lx);
    return node_call(callee, args, n, line);
error:
    while (n > 0)
        node_free(args[--n]);
    free(args);
    free(callee);
    return NULL;
}

static struct node *primary(struct parser *p)
{
    struct token t = p->lx.tok;
    switch (t.kind) {
    case TOK_NUM:
        lexer_next(&p->lx);
        return node_num(t.number, t.line);
    case TOK_NAME:
        lexer_next(&p->lx);
        if (p->lx.tok.kind == TOK_LPAREN) {
            char *callee = strndup(t.start, t.length);
            return callee ? call(p, callee, t.line) : NULL;
        }
        return node_var(t.start, t.length, t.line);
    case TOK_LPAREN: {
        lexer_next(&p->lx);
        struct node *n = expression(p, 0);
        if (n && p->lx.tok.kind != TOK_RPAREN) {
            node_free(n);
            return fail(p, "expected ')'");
        }
        lexer_next(&p->lx);
        return n;
    }
    case TOK_OP:
        if (t.length == 1 && *t.start == '-') {
            lexer_next(&p->lx);
            return node_neg(expression(p, 5), t.line);
        }
        /* fall through */
    default:
        return fail(p, "unexpected %s '%.*s'", token_name(t.kind), (int)t.length, t.start);
    }
}

static int precedence(const struct token *t)
{
    if (t->kind != TOK_OP || t->length != 1)
        return -1;
    switch (*t->start) {
    case '<': case '>': return 1;
    case '+': case '-': return 2;
    case '*': case '/': return 3;
    case '^': return 6;
    default: return -1;
    }
}

static struct node *expression(struct parser *p, int min)
{
    struct node *left = primary(p);
    while (left) {
        struct token op = p->lx.tok;
        int prec = precedence(&op);
        if (prec < 0 || prec < min)
            break;
        lexer_next(&p->lx);
        struct node *right = expression(p, *op.start == '^' ? prec : prec + 1);
        left = node_bin(*op.start, left, right, op.line);
    }
    return left;
}

struct node *parse(struct parser *p, const char *src)
{
    p->error[0] = '\0';
    lexer_init(&p->lx, src);
    struct node *n = expression(p, 0);
    if (n && n->kind == NODE_VAR && p->lx.tok.kind == TOK_OP && p->lx.tok.length == 1 &&
        *p->lx.tok.start == '=') {
        lexer_next(&p->lx);
        char *target = strdup(n->u.name);
        int line = n->line;
        node_free(n);
        if (!target)
            return NULL;
        n = node_let(target, expression(p, 0), line);
    }
    if (n && p->lx.tok.kind != TOK_END) {
        fail(p, "trailing %s", token_name(p->lx.tok.kind));
        node_free(n);
        return NULL;
    }
    return n;
}
