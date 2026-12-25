#ifndef EVAL_H
#define EVAL_H
#include "arena.h"
#include "ast.h"
#include <stdbool.h>
typedef bool (*builtin_fn)(const double *args, size_t nargs, double *out);
struct builtin {
    const char *name;
    builtin_fn fn;
};
struct binding {
    const char *name;
    double value;
};
struct env {
    struct arena names;
    struct binding *items;
    size_t n, cap;
    const struct builtin *builtins;
    size_t nbuiltins;
    char error[96];
};
void env_init(struct env *e);
void env_free(struct env *e);
bool env_set(struct env *e, const char *name, double value);
bool eval(struct env *e, const struct node *n, double *out);
#endif
