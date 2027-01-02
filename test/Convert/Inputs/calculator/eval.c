#include "eval.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

static bool do_max(const double *args, size_t n, double *out)
{
    if (n == 0)
        return false;
    *out = args[0];
    for (size_t i = 1; i < n; i++)
        if (args[i] > *out)
            *out = args[i];
    return true;
}
static bool do_sum(const double *args, size_t n, double *out)
{
    *out = 0;
    while (n--)
        *out += *args++;
    return true;
}
static bool do_sqrt(const double *args, size_t n, double *out)
{
    if (n != 1 || args[0] < 0)
        return false;
    *out = sqrt(args[0]);
    return true;
}

static const struct builtin builtins[] = {
    {"max", do_max}, {"sqrt", do_sqrt}, {"sum", do_sum},
};

void env_init(struct env *e)
{
    *e = (struct env){.builtins = builtins, .nbuiltins = sizeof builtins / sizeof builtins[0]};
    arena_init(&e->names);
}

void env_free(struct env *e)
{
    free(e->items);
    e->items = NULL;
    e->n = e->cap = 0;
    arena_free(&e->names);
}

static struct binding *lookup(const struct env *e, const char *name)
{
    size_t lo = 0, hi = e->n;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        int c = strcmp(name, e->items[mid].name);
        if (c == 0)
            return &e->items[mid];
        if (c < 0)
            hi = mid;
        else
            lo = mid + 1;
    }
    return NULL;
}

static int by_name(const void *a, const void *b)
{
    const struct binding *x = a, *y = b;
    return strcmp(x->name, y->name);
}

bool env_set(struct env *e, const char *name, double value)
{
    struct binding *b = lookup(e, name);
    if (b) {
        b->value = value;
        return true;
    }
    if (e->n == e->cap) {
        size_t cap = e->cap ? 2 * e->cap : 4;
        struct binding *items = realloc(e->items, cap * sizeof *items);
        if (!items)
            return false;
        e->items = items;
        e->cap = cap;
    }
    char *copy = arena_strdup(&e->names, name, strlen(name));
    if (!copy)
        return false;
    e->items[e->n++] = (struct binding){copy, value};
    qsort(e->items, e->n, sizeof *e->items, by_name);
    return true;
}

static bool eval_call(struct env *e, const struct node *n, double *out)
{
    const struct builtin *b = NULL;
    for (size_t i = 0; i < e->nbuiltins; i++)
        if (strcmp(e->builtins[i].name, n->u.call.callee) == 0)
            b = &e->builtins[i];
    if (!b) {
        snprintf(e->error, sizeof e->error, "line %d: no function '%s'", n->line, n->u.call.callee);
        return false;
    }
    double small[4], *args = small;
    if (n->u.call.nargs > 4) {
        args = malloc(n->u.call.nargs * sizeof *args);
        if (!args)
            return false;
    }
    bool ok = true;
    for (size_t i = 0; ok && i < n->u.call.nargs; i++)
        ok = eval(e, n->u.call.args[i], &args[i]);
    if (ok && !b->fn(args, n->u.call.nargs, out)) {
        snprintf(e->error, sizeof e->error, "line %d: bad arguments for '%s'", n->line, b->name);
        ok = false;
    }
    if (args != small)
        free(args);
    return ok;
}

bool eval(struct env *e, const struct node *n, double *out)
{
    double a, b;
    switch (n->kind) {
    case NODE_NUM:
        *out = n->u.number;
        return true;
    case NODE_VAR: {
        const struct binding *v = lookup(e, n->u.name);
        if (!v) {
            snprintf(e->error, sizeof e->error, "line %d: '%s' is not set", n->line, n->u.name);
            return false;
        }
        *out = v->value;
        return true;
    }
    case NODE_NEG:
        if (!eval(e, n->u.operand, &a))
            return false;
        *out = -a;
        return true;
    case NODE_BIN:
        if (!eval(e, n->u.bin.left, &a) || !eval(e, n->u.bin.right, &b))
            return false;
        switch (n->u.bin.op) {
        case '+': *out = a + b; break;
        case '-': *out = a - b; break;
        case '*': *out = a * b; break;
        case '/':
            if (b == 0) {
                snprintf(e->error, sizeof e->error, "line %d: division by zero", n->line);
                return false;
            }
            *out = a / b;
            break;
        case '^': *out = pow(a, b); break;
        case '<': *out = a < b; break;
        default: *out = a > b; break;
        }
        return true;
    case NODE_CALL:
        return eval_call(e, n, out);
    case NODE_LET:
        return eval(e, n->u.let.value, out) && env_set(e, n->u.let.target, *out);
    }
    return false;
}
