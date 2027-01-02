#include "eval.h"
#include "parser.h"
#include <stdio.h>
#include <stdlib.h>

static const char *const script[] = {
    "x = 3", "y = x * (2 + 4) - 1", "max(x, y, 12)", "sum(1, 2, 3, 4, 5, y)", "-x ^ 2",
    "sqrt(16) + 2 ^ 3 ^ 1", "z", "1 / 0", "foo(1)", "sqrt(-1)", "(1 + 2", "max(1 2)", "a = -(2 * 3)",
    "longer_name = a + x # comment", "b = 2", "c = 3", "longer_name + b * c", "1 < 2", "@", "",
    "sum(max(1, 2), sum(3, 4), sum())",
};

int main(int argc, char **argv)
{
    struct env env;
    struct parser p;
    env_init(&env);
    size_t n = argc > 1 ? (size_t)(argc - 1) : sizeof script / sizeof *script;
    int failed = 0;
    for (size_t i = 0; i < n; i++) {
        const char *src = argc > 1 ? argv[i + 1] : script[i];
        struct node *tree = parse(&p, src);
        if (!tree) {
            printf("%-28s error: %s\n", src, p.error);
            failed++;
            continue;
        }
        double v;
        node_print(tree, stdout);
        tree = node_fold(tree);
        if (!tree)
            break;
        if (eval(&env, tree, &v)) {
            printf(" = %g\n", v);
        } else {
            printf(" error: %s\n", env.error);
            failed++;
        }
        node_free(tree);
    }
    for (size_t i = 0; i < env.n; i++)
        printf("%s=%g%s", env.items[i].name, env.items[i].value, i + 1 < env.n ? " " : "\n");
    printf("%d failed, %zu bytes of names\n", failed, env.names.total);
    env_free(&env);
    return 0;
}
