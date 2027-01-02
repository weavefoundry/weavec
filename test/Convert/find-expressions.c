// The expressions of 'find', evaluated over a tree of files in memory.
// RUN: %convert %s
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct file {
  char *name;
  long size;
  bool dir;
  struct file **kids;
  int n;
} file;
typedef struct expr expr;
typedef bool test(const expr *e, const file *f, const char *path, int depth);
struct expr {
  test *run;
  const char *text;
  long number;
  char sign;
  expr *left, *right;
};
typedef struct {
  const char **args;
  int n, at;
  const char *error;
} parser;
typedef struct {
  char **items;
  int n, cap;
} lines;
static lines output;

static void emit(const char *text) {
  if (output.n == output.cap) {
    int cap = output.cap ? 2 * output.cap : 8;
    char **items = realloc(output.items, cap * sizeof *items);
    if (!items)
      exit(1);
    output.items = items;
    output.cap = cap;
  }
  output.items[output.n++] = strdup(text);
}
static bool glob(const char *p, const char *s) {
  for (; *p; p++, s++) {
    if (*p == '*') {
      while (*p == '*')
        p++;
      if (!*p)
        return true;
      for (; *s; s++)
        if (glob(p, s))
          return true;
      return false;
    }
    if (!*s || (*p != '?' && *p != *s))
      return false;
  }
  return !*s;
}
static bool run(const expr *e, const file *f, const char *path, int depth) {
  return e->run(e, f, path, depth);
}
static bool t_name(const expr *e, const file *f, const char *path, int depth) {
  (void)path;
  (void)depth;
  return glob(e->text, f->name);
}
static bool t_type(const expr *e, const file *f, const char *path, int depth) {
  (void)path;
  (void)depth;
  return f->dir == (*e->text == 'd');
}
static bool compare(const expr *e, long v) {
  return e->sign == '+'   ? v > e->number
         : e->sign == '-' ? v < e->number
                          : v == e->number;
}
static bool t_size(const expr *e, const file *f, const char *path, int depth) {
  (void)path;
  (void)depth;
  return compare(e, f->size);
}
static bool t_depth(const expr *e, const file *f, const char *path, int depth) {
  (void)path;
  (void)f;
  return compare(e, depth);
}
static bool t_print(const expr *e, const file *f, const char *path, int depth) {
  (void)e;
  (void)f;
  (void)depth;
  emit(path);
  return true;
}
static bool t_not(const expr *e, const file *f, const char *path, int depth) {
  return !run(e->left, f, path, depth);
}
static bool t_and(const expr *e, const file *f, const char *path, int depth) {
  return run(e->left, f, path, depth) && run(e->right, f, path, depth);
}
static bool t_or(const expr *e, const file *f, const char *path, int depth) {
  return run(e->left, f, path, depth) || run(e->right, f, path, depth);
}

static expr *make(test *run, expr *left, expr *right) {
  expr *e = calloc(1, sizeof *e);
  if (!e)
    exit(1);
  e->run = run;
  e->left = left;
  e->right = right;
  return e;
}
static void drop(expr *e) {
  if (!e)
    return;
  drop(e->left);
  drop(e->right);
  free(e);
}
static const char *peek(const parser *p) {
  return p->at < p->n ? p->args[p->at] : "";
}
static const char *next(parser *p) {
  return p->at < p->n ? p->args[p->at++] : "";
}
static bool accept(parser *p, const char *s) {
  if (strcmp(peek(p), s))
    return false;
  p->at++;
  return true;
}
static expr *fail(parser *p, const char *why) {
  if (!p->error)
    p->error = why;
  return NULL;
}
static expr *alternatives(parser *p);
static const struct {
  const char *name;
  test *run;
  bool number;
} tests[] = {
    {"-name", t_name, false},
    {"-type", t_type, false},
    {"-size", t_size, true},
    {"-depth", t_depth, true},
};
static expr *primary(parser *p) {
  if (accept(p, "!")) {
    expr *e = primary(p);
    return e ? make(t_not, e, NULL) : NULL;
  }
  if (accept(p, "(")) {
    expr *e = alternatives(p);
    if (e && !accept(p, ")")) {
      drop(e);
      return fail(p, "missing )");
    }
    return e;
  }
  if (accept(p, "-print"))
    return make(t_print, NULL, NULL);
  for (size_t i = 0; i < sizeof tests / sizeof *tests; i++) {
    if (!accept(p, tests[i].name))
      continue;
    if (p->at == p->n)
      return fail(p, "missing argument");
    expr *e = make(tests[i].run, NULL, NULL);
    e->text = next(p);
    if (tests[i].number) {
      const char *s = e->text;
      if (*s == '+' || *s == '-')
        e->sign = *s++;
      char *end;
      e->number = strtol(s, &end, 10);
      if (end == s || *end) {
        free(e);
        return fail(p, "bad number");
      }
    }
    return e;
  }
  return fail(p, "unknown test");
}
static expr *sequence(parser *p) {
  expr *e = primary(p);
  while (e && p->at < p->n && strcmp(peek(p), ")") && strcmp(peek(p), "-o")) {
    accept(p, "-a");
    expr *right = primary(p);
    if (!right) {
      drop(e);
      return NULL;
    }
    e = make(t_and, e, right);
  }
  return e;
}
static expr *alternatives(parser *p) {
  expr *e = sequence(p);
  while (e && accept(p, "-o")) {
    expr *right = sequence(p);
    if (!right) {
      drop(e);
      return NULL;
    }
    e = make(t_or, e, right);
  }
  return e;
}
static bool prints(const expr *e) {
  return e && (e->run == t_print || prints(e->left) || prints(e->right));
}

static file *new_file(const char *name, long size, bool is_dir) {
  file *f = calloc(1, sizeof *f);
  if (!f)
    exit(1);
  f->name = strdup(name);
  f->size = size;
  f->dir = is_dir;
  return f;
}
static file *add(file *dir, const char *name, long size, bool is_dir) {
  file **kids = realloc(dir->kids, (dir->n + 1) * sizeof *kids);
  if (!kids)
    exit(1);
  dir->kids = kids;
  file *f = new_file(name, size, is_dir);
  dir->kids[dir->n++] = f;
  return f;
}
static void release(file *f) {
  for (int i = 0; i < f->n; i++)
    release(f->kids[i]);
  free(f->kids);
  free(f->name);
  free(f);
}
static void walk(const file *f, const expr *e, const char *prefix, int depth) {
  size_t n = strlen(prefix) + strlen(f->name) + 2;
  char *path = malloc(n);
  if (!path)
    exit(1);
  snprintf(path, n, "%s%s%s", prefix, *prefix ? "/" : "", f->name);
  run(e, f, path, depth);
  for (int i = 0; i < f->n; i++)
    walk(f->kids[i], e, path, depth + 1);
  free(path);
}
static void find(const file *root, const char **args, int n) {
  parser p = {args, n, 0, NULL};
  expr *e = alternatives(&p);
  if (e && p.at < p.n) {
    drop(e);
    e = fail(&p, "extra )");
  }
  for (int i = 0; i < n; i++)
    printf("%s%s", args[i], i + 1 < n ? " " : ":");
  if (!e) {
    printf(" error: %s\n", p.error);
    return;
  }
  if (!prints(e))
    e = make(t_and, e, make(t_print, NULL, NULL));
  walk(root, e, "", 0);
  for (int i = 0; i < output.n; i++) {
    printf(" %s", output.items[i]);
    free(output.items[i]);
  }
  output.n = 0;
  printf("\n");
  drop(e);
}
#define FIND(...)                                                              \
  find(root, (const char *[]){__VA_ARGS__},                                    \
       sizeof((const char *[]){__VA_ARGS__}) / sizeof(char *))
int main(void) {
  file *root = new_file("src", 0, true);
  add(root, "main.c", 120, false);
  add(root, "util.h", 12, false);
  file *lib = add(root, "lib", 0, true);
  add(lib, "list.c", 80, false);
  add(lib, "list.h", 20, false);
  add(add(lib, "x64", 0, true), "list.s", 300, false);
  FIND("-name", "*.c");
  FIND("-type", "d", "-depth", "+0");
  FIND("(", "-name", "*.h", "-o", "-size", "+100", ")", "!", "-name", "m*");
  FIND("-name", "list.?", "-size", "-50", "-print", "-o", "-type", "d",
       "-print");
  FIND("-size", "many");
  FIND("(", "-type", "f");
  FIND("-name");
  FIND("-type", "f", ")");
  FIND("-name", "*.c", "-o", "-perm");
  free(output.items);
  release(root);
  return 0;
}
