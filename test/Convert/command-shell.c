// A small shell: a table of commands, variables and a history.
// RUN: %convert %s
/* A small command interpreter: a table of commands, variables, history. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_ARGS 8
#define HISTORY 4

struct shell;
typedef int (*command_fn)(struct shell *sh, int argc, char **argv);

struct command {
    const char *name;
    command_fn run;
    int min_args;
    const char *help;
};

struct var {
    char *name;
    char *value;
    struct var *next;
};

struct shell {
    struct var *vars;
    char *history[HISTORY];
    int nhistory;
    int running;
    FILE *out;
};

static int cmd_set(struct shell *sh, int argc, char **argv);
static int cmd_get(struct shell *sh, int argc, char **argv);
static int cmd_unset(struct shell *sh, int argc, char **argv);
static int cmd_add(struct shell *sh, int argc, char **argv);
static int cmd_history(struct shell *sh, int argc, char **argv);
static int cmd_help(struct shell *sh, int argc, char **argv);
static int cmd_quit(struct shell *sh, int argc, char **argv);

static const struct command commands[] = {
    { "set", cmd_set, 2, "set NAME VALUE" },
    { "get", cmd_get, 1, "get NAME" },
    { "unset", cmd_unset, 1, "unset NAME" },
    { "add", cmd_add, 2, "add A B" },
    { "history", cmd_history, 0, "history" },
    { "help", cmd_help, 0, "help" },
    { "quit", cmd_quit, 0, "quit" },
    { NULL, NULL, 0, NULL }
};

static struct var *lookup(struct shell *sh, const char *name)
{
    for (struct var *v = sh->vars; v != NULL; v = v->next)
        if (!strcmp(v->name, name))
            return v;
    return NULL;
}

static int cmd_set(struct shell *sh, int argc, char **argv)
{
    (void)argc;
    struct var *v = lookup(sh, argv[1]);
    if (v) {
        free(v->value);
        v->value = strdup(argv[2]);
        return v->value ? 0 : -ENOMEM;
    }
    v = malloc(sizeof(*v));
    if (!v)
        return -ENOMEM;
    v->name = strdup(argv[1]);
    v->value = strdup(argv[2]);
    v->next = sh->vars;
    sh->vars = v;
    return 0;
}

static int cmd_get(struct shell *sh, int argc, char **argv)
{
    (void)argc;
    const struct var *v = lookup(sh, argv[1]);
    if (!v)
        return -ENOENT;
    fprintf(sh->out, "%s\n", v->value);
    return 0;
}

static int cmd_unset(struct shell *sh, int argc, char **argv)
{
    (void)argc;
    for (struct var **pp = &sh->vars; *pp; pp = &(*pp)->next) {
        struct var *v = *pp;
        if (strcmp(v->name, argv[1]) == 0) {
            *pp = v->next;
            free(v->name);
            free(v->value);
            free(v);
            return 0;
        }
    }
    return -ENOENT;
}

static int cmd_add(struct shell *sh, int argc, char **argv)
{
    long sum = 0;
    for (int i = 1; i < argc; i++) {
        char *end;
        errno = 0;
        long v = strtol(argv[i], &end, 10);
        if (errno || *end != '\0')
            return -EINVAL;
        sum += v;
    }
    fprintf(sh->out, "%ld\n", sum);
    return 0;
}

static int cmd_history(struct shell *sh, int argc, char **argv)
{
    (void)argc;
    (void)argv;
    for (int i = 0; i < sh->nhistory; i++)
        fprintf(sh->out, "%d %s\n", i + 1, sh->history[i]);
    return 0;
}

static int cmd_help(struct shell *sh, int argc, char **argv)
{
    (void)argc;
    (void)argv;
    for (const struct command *c = commands; c->name; c++)
        fprintf(sh->out, "%-10s %s\n", c->name, c->help);
    return 0;
}

static int cmd_quit(struct shell *sh, int argc, char **argv)
{
    (void)argc;
    (void)argv;
    sh->running = 0;
    return 0;
}

static void remember(struct shell *sh, const char *line)
{
    char *copy = strdup(line);
    if (!copy)
        return;
    if (sh->nhistory == HISTORY) {
        free(sh->history[0]);
        memmove(&sh->history[0], &sh->history[1], (HISTORY - 1) * sizeof(sh->history[0]));
        sh->nhistory--;
    }
    sh->history[sh->nhistory++] = copy;
}

static int split(char *line, char **argv, int max)
{
    int argc = 0;
    char *p = line;
    while (*p) {
        while (*p == ' ')
            *p++ = '\0';
        if (!*p)
            break;
        if (argc == max - 1)
            break;
        argv[argc++] = p;
        while (*p && *p != ' ')
            p++;
    }
    argv[argc] = NULL;
    return argc;
}

static int execute(struct shell *sh, const char *text)
{
    char line[128];
    char *argv[MAX_ARGS];
    snprintf(line, sizeof line, "%s", text);
    remember(sh, line);
    int argc = split(line, argv, MAX_ARGS);
    if (argc == 0)
        return 0;
    for (const struct command *c = commands; c->name; c++) {
        if (strcmp(c->name, argv[0]))
            continue;
        if (argc - 1 < c->min_args) {
            fprintf(sh->out, "usage: %s\n", c->help);
            return -EINVAL;
        }
        return c->run(sh, argc, argv);
    }
    return -ENOSYS;
}

static void shell_free(struct shell *sh)
{
    while (sh->vars) {
        struct var *next = sh->vars->next;
        free(sh->vars->name);
        free(sh->vars->value);
        free(sh->vars);
        sh->vars = next;
    }
    for (int i = 0; i < sh->nhistory; i++)
        free(sh->history[i]);
    sh->nhistory = 0;
}

int main(void)
{
    static const char *const script[] = {
        "set name world", "get name", "set name moon", "get name", "add 1 2 39", "add 1 x",
        "unset name", "get name", "set a", "history", "help", "bogus", "quit", "get never",
    };
    struct shell sh = { .running = 1, .out = stdout };
    for (size_t i = 0; i < sizeof script / sizeof *script && sh.running; i++) {
        int rc = execute(&sh, script[i]);
        if (rc < 0)
            printf("error: %s\n", strerror(-rc));
    }
    shell_free(&sh);
    return 0;
}
