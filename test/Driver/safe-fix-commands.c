// A parser of command lines, whose values are of several types (RFC 0061,
// amendment 107).
// RUN: rm -rf %t && split-file %s %t
// RUN: %weavec_cc -O1 %t/command.c %t/main.c %t/parse.c -o %t/before && %t/before | FileCheck %s --check-prefix=OUT
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix . | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --input-file=%t/cli.h --check-prefix=CLI_H
// RUN: %weavec_cc -O1 -fno-weavec %t/command.c %t/main.c %t/parse.c -o %t/plain && %t/plain | FileCheck %s --check-prefix=OUT
// RUN: %weavec_cc -O1 -fweavec-safe %t/command.c %t/main.c %t/parse.c -o %t/after && %t/after | FileCheck %s --check-prefix=OUT
// FIX: errors before, 0 after
// OUT: {{^}}usage: notes [options] <command>{{$}}
// OUT-NEXT: {{^}}  -v, --verbose  says more{{$}}
// OUT-NEXT: {{^}}  add            adds a note{{$}}
// OUT-NEXT: {{^}}  remote         other stores{{$}}
// OUT-NEXT: {{^}}add one: first note #red #blue (verbose){{$}}
// OUT-NEXT: {{^}}add b: -x --title{{$}}
// OUT-NEXT: {{^}}usage: notes remote <command>{{$}}
// OUT-NEXT: {{^}}  list           lists them{{$}}
// OUT-NEXT: {{^}}error: a flag takes no value: '-vv'{{$}}
// OUT-NEXT: {{^}}list 12, 2{{$}}
// OUT-NEXT: {{^}}error: no number: 'x'{{$}}
// OUT-NEXT: {{^}}error: no value for '--limit'{{$}}
// OUT-NEXT: {{^}}error: unknown command 'remove'{{$}}
// OUT-NEXT: {{^}}error: unknown option '--what'{{$}}
// OUT-NEXT: {{^}}3 calls{{$}}
// CLI_H: char *WEAVEC_OWNED text WEAVEC_WHEN(OPT_TEXT);
// CLI_H: long number WEAVEC_WHEN(OPT_FLAG, OPT_NUMBER);
// CLI_H: } list WEAVEC_WHEN(OPT_LIST);
// CLI_H: command *command_add(command *WEAVEC_ESCAPES parent, command *WEAVEC_OWNED child);
// CLI_H: const value *matches_get(const matches *m WEAVEC_LIFETIMEBOUND, const char *name);
//--- cli.h
#ifndef CLI_H
#define CLI_H
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
/* Commands in commands, each with options; what was parsed is a `matches`. */
enum opt_kind { OPT_FLAG, OPT_TEXT, OPT_NUMBER, OPT_LIST };
typedef struct option {
  char *name;
  char letter;
  enum opt_kind kind;
  char *help;
  struct option *next;
} option;
struct matches;
typedef int (*run_fn)(const struct matches *m, FILE *out, void *context);
typedef struct command {
  char *name;
  char *about;
  option *options;
  struct command *children;
  struct command *next;
  struct command *parent;
  run_fn run;
} command;
typedef struct value {
  const option *of;
  enum opt_kind kind;
  union {
    char *text;
    long number;
    struct {
      char **items;
      size_t count;
    } list;
  } as;
  struct value *next;
} value;
typedef struct matches {
  const command *chosen;
  value *values;
  char **rest;
  size_t nrest;
  char *error;
} matches;
command *command_new(const char *name, const char *about, run_fn run);
command *command_add(command *parent, command *child);
bool command_option(command *c, const char *name, char letter,
                    enum opt_kind kind, const char *help);
void command_free(command *c);
void command_help(const command *c, FILE *out);
matches *command_parse(const command *root, int argc, const char *const *argv);
const value *matches_get(const matches *m, const char *name);
void matches_free(matches *m);
char *command_path(const command *c);
#endif
//--- command.c
#include "cli.h"
#include <stdlib.h>
#include <string.h>
command *command_new(const char *name, const char *about, run_fn run) {
  command *c = calloc(1, sizeof(command));
  if (c == NULL)
    return NULL;
  c->name = strdup(name);
  c->about = strdup(about);
  c->run = run;
  if (c->name == NULL || c->about == NULL) {
    command_free(c);
    return NULL;
  }
  return c;
}
/* Takes `child` over, also where it is null; gives it back to add more to it.
 */
command *command_add(command *parent, command *child) {
  if (parent == NULL || child == NULL) {
    command_free(child);
    return NULL;
  }
  child->parent = parent;
  command **at = &parent->children;
  while (*at != NULL)
    at = &(*at)->next;
  *at = child;
  return child;
}
bool command_option(command *c, const char *name, char letter,
                    enum opt_kind kind, const char *help) {
  if (c == NULL)
    return false;
  option *o = calloc(1, sizeof(option));
  if (o == NULL)
    return false;
  o->name = strdup(name);
  o->help = strdup(help);
  if (o->name == NULL || o->help == NULL) {
    free(o->name);
    free(o->help);
    free(o);
    return false;
  }
  o->letter = letter;
  o->kind = kind;
  option *last = c->options;
  if (last == NULL) {
    c->options = o;
  } else {
    while (last->next != NULL)
      last = last->next;
    last->next = o;
  }
  return true;
}
void command_free(command *c) {
  if (c == NULL)
    return;
  while (c->options != NULL) {
    option *o = c->options;
    c->options = o->next;
    free(o->name);
    free(o->help);
    free(o);
  }
  for (command *child = c->children, *next; child != NULL; child = next) {
    next = child->next;
    command_free(child);
  }
  free(c->name);
  free(c->about);
  free(c);
}
char *command_path(const command *c) {
  char *before = c->parent != NULL ? command_path(c->parent) : NULL;
  if (c->parent != NULL && before == NULL)
    return NULL;
  size_t size = (before ? strlen(before) + 1 : 0) + strlen(c->name) + 1;
  char *path = malloc(size);
  if (path != NULL)
    snprintf(path, size, "%s%s%s", before ? before : "", before ? " " : "",
             c->name);
  free(before);
  return path;
}
void command_help(const command *c, FILE *out) {
  char *path = command_path(c);
  fprintf(out, "usage: %s%s%s\n", path ? path : c->name,
          c->options ? " [options]" : "", c->children ? " <command>" : "");
  free(path);
  for (const option *o = c->options; o != NULL; o = o->next) {
    if (o->letter)
      fprintf(out, "  -%c, ", o->letter);
    else
      fprintf(out, "      ");
    fprintf(out, "--%-8s %s\n", o->name, o->help);
  }
  for (const command *child = c->children; child != NULL; child = child->next)
    fprintf(out, "  %-14s %s\n", child->name, child->about);
}
//--- main.c
#include "cli.h"
#include <stdlib.h>
#include <string.h>
static int add(const matches *m, FILE *out, void *context) {
  int *calls = context;
  ++*calls;
  const value *tags = matches_get(m, "tag");
  const value *title = matches_get(m, "title");
  fprintf(out, "add %s:", title ? title->as.text : "(none)");
  for (size_t i = 0; i < m->nrest; i++)
    fprintf(out, " %s", m->rest[i]);
  if (tags)
    for (size_t i = 0; i < tags->as.list.count; i++)
      fprintf(out, " #%s", tags->as.list.items[i]);
  fprintf(out, "%s\n", matches_get(m, "verbose") ? " (verbose)" : "");
  return 0;
}
static int list(const matches *m, FILE *out, void *context) {
  int *calls = context;
  ++*calls;
  const value *limit = matches_get(m, "limit");
  const value *verbose = matches_get(m, "verbose");
  fprintf(out, "list %ld, %ld\n", limit ? limit->as.number : -1L,
          verbose ? verbose->as.number : 0L);
  return 0;
}
static command *build(void) {
  command *root = command_new("notes", "keeps notes", NULL);
  if (!root)
    return NULL;
  bool ok = command_option(root, "verbose", 'v', OPT_FLAG, "says more");
  command *a = command_add(root, command_new("add", "adds a note", add));
  ok = command_option(a, "title", 't', OPT_TEXT, "its title") && ok;
  ok = command_option(a, "tag", 0, OPT_LIST, "one of its tags") && ok;
  command *remote =
      command_add(root, command_new("remote", "other stores", NULL));
  command *l = command_add(remote, command_new("list", "lists them", list));
  ok = command_option(l, "limit", 'n', OPT_NUMBER, "at most so many") && ok;
  if (!ok) {
    command_free(root);
    return NULL;
  }
  return root;
}
static void run(const command *root, const char *line, int *calls) {
  char *copy = strdup(line);
  const char *argv[16];
  int argc = 0;
  if (!copy)
    return;
  for (char *word = strtok(copy, " "); word && argc < 16;
       word = strtok(NULL, " "))
    argv[argc++] = word;
  matches *m = command_parse(root, argc, argv);
  if (m && m->error)
    printf("error: %s\n", m->error);
  else if (m && m->chosen->run)
    m->chosen->run(m, stdout, calls);
  else if (m)
    command_help(m->chosen, stdout);
  matches_free(m);
  free(copy);
}
int main(void) {
  command *root = build();
  if (!root)
    return 1;
  int calls = 0;
  run(root, "", &calls);
  run(root, "add -t one --tag=red --tag blue -v first note", &calls);
  run(root, "add --title a --title b -- -x --title", &calls);
  run(root, "remote -v", &calls);
  run(root, "remote list -vv", &calls);
  run(root, "-v remote list -v -n12", &calls);
  run(root, "remote list --limit x", &calls);
  run(root, "remote list --limit", &calls);
  run(root, "remove", &calls);
  run(root, "add --what", &calls);
  printf("%d calls\n", calls);
  command_free(root);
  return 0;
}
//--- parse.c
#include "cli.h"
#include <errno.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
static bool fail(matches *m, const char *what, const char *which) {
  size_t size = strlen(what) + strlen(which) + 4;
  free(m->error);
  m->error = malloc(size);
  if (m->error != NULL)
    snprintf(m->error, size, "%s '%s'", what, which);
  return false;
}
/* An option of the command, or of one above it. */
static const option *find_option(const command *c, const char *name, size_t len,
                                 char letter) {
  for (; c != NULL; c = c->parent)
    for (const option *o = c->options; o != NULL; o = o->next)
      if (name ? strlen(o->name) == len && strncmp(o->name, name, len) == 0
               : o->letter == letter)
        return o;
  return NULL;
}
static const command *find_child(const command *c, const char *name) {
  for (const command *child = c->children; child != NULL; child = child->next)
    if (strcmp(child->name, name) == 0)
      return child;
  return NULL;
}
static value *value_for(matches *m, const option *o) {
  for (value *v = m->values; v != NULL; v = v->next)
    if (v->of == o)
      return v;
  value *v = calloc(1, sizeof(value));
  if (v == NULL)
    return NULL;
  v->of = o;
  v->kind = o->kind;
  v->next = m->values;
  m->values = v;
  return v;
}
static bool set_value(matches *m, const option *o, const char *given) {
  value *v = value_for(m, o);
  if (v == NULL)
    return fail(m, "no memory for", o->name);
  switch (v->kind) {
  case OPT_FLAG:
    v->as.number++;
    return true;
  case OPT_NUMBER: {
    char *end = NULL;
    errno = 0;
    long n = strtol(given, &end, 10);
    if (errno != 0 || end == given || *end != '\0')
      return fail(m, "no number:", given);
    v->as.number = n;
    return true;
  }
  case OPT_TEXT: {
    char *copy = strdup(given);
    if (copy == NULL)
      return fail(m, "no memory for", o->name);
    free(v->as.text);
    v->as.text = copy;
    return true;
  }
  case OPT_LIST: {
    char **items =
        realloc(v->as.list.items, (v->as.list.count + 1) * sizeof(char *));
    if (items == NULL)
      return fail(m, "no memory for", o->name);
    v->as.list.items = items;
    items[v->as.list.count] = strdup(given);
    if (items[v->as.list.count] == NULL)
      return fail(m, "no memory for", o->name);
    v->as.list.count++;
    return true;
  }
  }
  return false;
}
static bool add_rest(matches *m, const char *text) {
  char **rest = realloc(m->rest, (m->nrest + 1) * sizeof(char *));
  if (rest == NULL)
    return fail(m, "no memory for", text);
  m->rest = rest;
  rest[m->nrest] = strdup(text);
  if (rest[m->nrest] == NULL)
    return fail(m, "no memory for", text);
  m->nrest++;
  return true;
}
static bool parse_one(matches *m, int argc, const char *const *argv, int *i,
                      bool *plain) {
  const char *arg = argv[*i];
  if (*plain || arg[0] != '-' || arg[1] == '\0') {
    const command *child =
        m->nrest == 0 && !*plain ? find_child(m->chosen, arg) : NULL;
    if (child != NULL) {
      m->chosen = child;
      return true;
    }
    if (m->chosen->children != NULL)
      return fail(m, "unknown command", arg);
    return add_rest(m, arg);
  }
  if (strcmp(arg, "--") == 0) {
    *plain = true;
    return true;
  }
  const option *o = NULL;
  const char *given = NULL;
  if (arg[1] == '-') {
    const char *name = arg + 2;
    const char *equal = strchr(name, '=');
    o = find_option(m->chosen, name,
                    equal ? (size_t)(equal - name) : strlen(name), 0);
    given = equal ? equal + 1 : NULL;
  } else {
    o = find_option(m->chosen, NULL, 0, arg[1]);
    given = arg[2] ? arg + 2 : NULL;
  }
  if (o == NULL)
    return fail(m, "unknown option", arg);
  if (o->kind == OPT_FLAG && given != NULL)
    return fail(m, "a flag takes no value:", arg);
  if (o->kind != OPT_FLAG && given == NULL) {
    if (*i + 1 >= argc)
      return fail(m, "no value for", arg);
    given = argv[++*i];
  }
  return set_value(m, o, given);
}
matches *command_parse(const command *root, int argc, const char *const *argv) {
  matches *m = calloc(1, sizeof(matches));
  if (m == NULL)
    return NULL;
  m->chosen = root;
  bool plain = false;
  for (int i = 0; i < argc; i++)
    if (!parse_one(m, argc, argv, &i, &plain))
      break;
  return m;
}
const value *matches_get(const matches *m, const char *name) {
  for (const value *v = m->values; v != NULL; v = v->next)
    if (strcmp(v->of->name, name) == 0)
      return v;
  return NULL;
}
void matches_free(matches *m) {
  if (m == NULL)
    return;
  value *v = m->values;
  while (v != NULL) {
    value *next = v->next;
    if (v->kind == OPT_TEXT) {
      free(v->as.text);
    } else if (v->kind == OPT_LIST) {
      for (size_t i = 0; i < v->as.list.count; i++)
        free(v->as.list.items[i]);
      free(v->as.list.items);
    }
    free(v);
    v = next;
  }
  for (size_t i = 0; i < m->nrest; i++)
    free(m->rest[i]);
  free(m->rest);
  free(m->error);
  free(m);
}
