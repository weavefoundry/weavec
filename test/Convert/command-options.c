// Options of commands, in a tagged union, whose list grows in place.
// RUN: %convert %s
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum opt_type { OPT_FLAG, OPT_INT, OPT_STRING, OPT_LIST };

struct option {
  struct option *next;
  char *name;
  char short_name;
  char *help;
  enum opt_type type;
  union {
    bool flag;
    long number;
    char *string;
    struct {
      char **items;
      size_t count;
    } list;
  } value;
};

struct command {
  struct command *next;
  char *name;
  char *help;
  struct option *options;
  int (*run)(const struct command *cmd, char **args, int count);
};

struct app {
  char *name;
  struct command *commands;
  char *error;
};

static void *xmalloc(size_t size) {
  void *p = malloc(size);
  if (p == NULL)
    abort();
  return p;
}

static char *copy(const char *text) {
  size_t n = strlen(text) + 1;
  char *result = xmalloc(n);
  memcpy(result, text, n);
  return result;
}

static void fail(struct app *app, const char *format, ...) {
  va_list args;
  va_start(args, format);
  int n = vsnprintf(NULL, 0, format, args);
  va_end(args);
  char *text = xmalloc((size_t)n + 1);
  va_start(args, format);
  vsnprintf(text, (size_t)n + 1, format, args);
  va_end(args);
  free(app->error);
  app->error = text;
}

static struct command *
add_command(struct app *app, const char *name, const char *help,
            int (*run)(const struct command *, char **, int)) {
  struct command *cmd = calloc(1, sizeof *cmd);
  if (cmd == NULL)
    abort();
  cmd->name = copy(name);
  cmd->help = copy(help);
  cmd->run = run;
  struct command **at = &app->commands;
  while (*at != NULL)
    at = &(*at)->next;
  *at = cmd;
  return cmd;
}

static struct option *add_option(struct command *cmd, const char *name,
                                 char short_name, enum opt_type type,
                                 const char *help) {
  struct option *opt = calloc(1, sizeof *opt);
  if (opt == NULL)
    abort();
  opt->name = copy(name);
  opt->short_name = short_name;
  opt->help = copy(help);
  opt->type = type;
  struct option **at = &cmd->options;
  while (*at != NULL)
    at = &(*at)->next;
  *at = opt;
  return opt;
}

static struct option *find_option(const struct command *cmd, const char *name,
                                  size_t length) {
  for (struct option *o = cmd->options; o != NULL; o = o->next)
    if (strlen(o->name) == length && memcmp(o->name, name, length) == 0)
      return o;
  return NULL;
}

static struct option *find_short(const struct command *cmd, char c) {
  for (struct option *o = cmd->options; o != NULL; o = o->next)
    if (o->short_name == c)
      return o;
  return NULL;
}

static bool set_option(struct app *app, struct option *opt, const char *text) {
  switch (opt->type) {
  case OPT_FLAG:
    opt->value.flag = true;
    return true;
  case OPT_INT: {
    char *end;
    errno = 0;
    long n = strtol(text, &end, 10);
    if (end == text || *end != '\0' || errno == ERANGE) {
      fail(app, "--%s: '%s' is not a number", opt->name, text);
      return false;
    }
    opt->value.number = n;
    return true;
  }
  case OPT_STRING:
    free(opt->value.string);
    opt->value.string = copy(text);
    return true;
  case OPT_LIST: {
    size_t n = opt->value.list.count;
    char **items = realloc(opt->value.list.items, (n + 1) * sizeof *items);
    if (items == NULL)
      abort();
    items[n] = copy(text);
    opt->value.list.items = items;
    opt->value.list.count = n + 1;
    return true;
  }
  }
  return false;
}

static int parse(struct app *app, struct command *cmd, char **argv, int argc,
                 char **rest) {
  int count = 0;
  bool only_args = false;
  for (int i = 0; i < argc; i++) {
    const char *arg = argv[i];
    if (only_args || arg[0] != '-' || arg[1] == '\0') {
      rest[count++] = argv[i];
      continue;
    }
    if (strcmp(arg, "--") == 0) {
      only_args = true;
      continue;
    }
    struct option *opt;
    const char *value = NULL;
    if (arg[1] == '-') {
      const char *name = arg + 2;
      const char *equals = strchr(name, '=');
      size_t length = equals != NULL ? (size_t)(equals - name) : strlen(name);
      opt = find_option(cmd, name, length);
      if (equals != NULL)
        value = equals + 1;
      if (opt == NULL) {
        fail(app, "unknown option '--%.*s'", (int)length, name);
        return -1;
      }
    } else {
      opt = find_short(cmd, arg[1]);
      if (opt == NULL) {
        fail(app, "unknown option '-%c'", arg[1]);
        return -1;
      }
      if (arg[2] != '\0')
        value = arg + 2;
    }
    if (opt->type != OPT_FLAG && value == NULL) {
      if (i + 1 == argc) {
        fail(app, "--%s needs a value", opt->name);
        return -1;
      }
      value = argv[++i];
    }
    if (!set_option(app, opt, value != NULL ? value : ""))
      return -1;
  }
  return count;
}

static void print_help(const struct app *app) {
  printf("usage: %s COMMAND [OPTIONS]\n", app->name);
  for (const struct command *c = app->commands; c != NULL; c = c->next) {
    printf("  %-8s %s\n", c->name, c->help);
    for (const struct option *o = c->options; o != NULL; o = o->next) {
      static const char *const kinds[] = {"", "=N", "=TEXT", "=TEXT..."};
      char left[40];
      snprintf(left, sizeof left, "-%c, --%s%s", o->short_name, o->name,
               kinds[o->type]);
      printf("    %-22s %s\n", left, o->help);
    }
  }
}

static int dispatch(struct app *app, char **argv, int argc) {
  if (argc == 0) {
    print_help(app);
    return 2;
  }
  struct command *cmd = app->commands;
  while (cmd != NULL && strcmp(cmd->name, argv[0]) != 0)
    cmd = cmd->next;
  if (cmd == NULL) {
    fail(app, "unknown command '%s'", argv[0]);
    return 2;
  }
  char **rest = xmalloc((size_t)argc * sizeof *rest);
  int count = parse(app, cmd, argv + 1, argc - 1, rest);
  int code = count < 0 ? 2 : cmd->run(cmd, rest, count);
  free(rest);
  return code;
}

static void free_app(struct app *app) {
  struct command *cmd = app->commands;
  while (cmd != NULL) {
    struct command *next_cmd = cmd->next;
    struct option *opt = cmd->options;
    while (opt != NULL) {
      struct option *next_opt = opt->next;
      if (opt->type == OPT_STRING) {
        free(opt->value.string);
      } else if (opt->type == OPT_LIST) {
        for (size_t i = 0; i < opt->value.list.count; i++)
          free(opt->value.list.items[i]);
        free(opt->value.list.items);
      }
      free(opt->name);
      free(opt->help);
      free(opt);
      opt = next_opt;
    }
    free(cmd->name);
    free(cmd->help);
    free(cmd);
    cmd = next_cmd;
  }
  free(app->name);
  free(app->error);
}

static int run_copy(const struct command *cmd, char **args, int count) {
  const struct option *verbose = find_option(cmd, "verbose", 7);
  const struct option *jobs = find_option(cmd, "jobs", 4);
  const struct option *exclude = find_option(cmd, "exclude", 7);
  if (verbose != NULL && verbose->type == OPT_FLAG && verbose->value.flag)
    printf("copying %d files", count);
  else
    printf("copy");
  if (jobs != NULL && jobs->type == OPT_INT)
    printf(" with %ld jobs", jobs->value.number);
  puts("");
  for (int i = 0; i < count; i++) {
    bool skip = false;
    if (exclude != NULL && exclude->type == OPT_LIST)
      for (size_t k = 0; k < exclude->value.list.count; k++)
        skip = skip || strstr(args[i], exclude->value.list.items[k]) != NULL;
    printf("  %s%s\n", args[i], skip ? " (skipped)" : "");
  }
  return 0;
}

static int run_greet(const struct command *cmd, char **args, int count) {
  const struct option *name = find_option(cmd, "name", 4);
  const char *who =
      name != NULL && name->type == OPT_STRING && name->value.string != NULL
          ? name->value.string
          : "world";
  char *loud = copy(who);
  for (char *p = loud; *p != '\0'; p++)
    *p = (char)toupper((unsigned char)*p);
  printf("hello, %s (%s)%s%s\n", who, loud, count > 0 ? " and " : "",
         count > 0 ? args[0] : "");
  free(loud);
  return count > 1 ? 1 : 0;
}

static void run(char *line) {
  struct app app = {.name = copy("tool")};
  struct command *cp = add_command(&app, "copy", "copy files", run_copy);
  add_option(cp, "verbose", 'v', OPT_FLAG, "say what is done");
  add_option(cp, "jobs", 'j', OPT_INT, "how many at once")->value.number = 1;
  add_option(cp, "exclude", 'x', OPT_LIST, "leave these out");
  struct command *greet = add_command(&app, "greet", "say hello", run_greet);
  add_option(greet, "name", 'n', OPT_STRING, "whom to greet");

  char *argv[16];
  int argc = 0;
  for (char *word = strtok(line, " "); word != NULL && argc < 16;
       word = strtok(NULL, " "))
    argv[argc++] = word;
  int code = dispatch(&app, argv, argc);
  if (app.error != NULL)
    printf("error: %s\n", app.error);
  printf("-> %d\n", code);
  free_app(&app);
}

int main(void) {
  char lines[][64] = {
      "",
      "copy -v -j4 a.txt b.o --exclude=.o -x tmp c.tmp",
      "copy --jobs four x",
      "copy --jobs",
      "copy -q",
      "copy --what=1",
      "copy -- -v",
      "greet",
      "greet --name ann -n bob you",
      "greet a b",
      "sing",
  };
  for (size_t i = 0; i < sizeof lines / sizeof *lines; i++) {
    printf("$ tool %s\n", lines[i]);
    run(lines[i]);
  }
}
