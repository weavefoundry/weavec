// A shell without processes: a parser that makes a tree of commands, variables
// that are expanded, and builtins that write into buffers.
// RUN: %convert %s
#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  char *data;
  size_t len, cap;
} Buf;

static void buf_add(Buf *b, const char *s, size_t n) {
  if (b->len + n + 1 > b->cap) {
    size_t cap = (b->len + n + 1) * 2;
    char *data = realloc(b->data, cap);
    if (!data)
      abort();
    b->data = data;
    b->cap = cap;
  }
  memcpy(b->data + b->len, s, n);
  b->len += n;
  b->data[b->len] = '\0';
}
static void buf_str(Buf *b, const char *s) { buf_add(b, s, strlen(s)); }
static void buf_free(Buf *b) {
  free(b->data);
  *b = (Buf){0};
}

typedef enum { CMD, PIPE, SEQ, AND } Kind;
typedef struct Node Node;
struct Node {
  Kind kind;
  union {
    struct {
      char **argv;
      int argc;
      char *in, *out;
      bool append;
    } cmd;
    struct {
      Node *left, *right;
    } two;
  } u;
};

typedef struct Var {
  char *name, *value;
  struct Var *next;
} Var;
typedef struct File {
  char *name;
  Buf data;
  struct File *next;
} File;
typedef struct {
  Var *vars;
  File *files;
  int status;
} Shell;

static char *copy(const char *s, size_t n) {
  char *p = malloc(n + 1);
  if (!p)
    abort();
  memcpy(p, s, n);
  p[n] = '\0';
  return p;
}

static const char *get(const Shell *sh, const char *name) {
  for (const Var *v = sh->vars; v; v = v->next)
    if (strcmp(v->name, name) == 0)
      return v->value;
  return "";
}
static void set(Shell *sh, const char *name, const char *value) {
  for (Var *v = sh->vars; v; v = v->next)
    if (strcmp(v->name, name) == 0) {
      char *next = copy(value, strlen(value));
      free(v->value);
      v->value = next;
      return;
    }
  Var *v = malloc(sizeof *v);
  if (!v)
    abort();
  v->name = copy(name, strlen(name));
  v->value = copy(value, strlen(value));
  v->next = sh->vars;
  sh->vars = v;
}
static File *open_file(Shell *sh, const char *name, bool create) {
  File **at = &sh->files;
  while (*at && strcmp((*at)->name, name) < 0)
    at = &(*at)->next;
  if (*at && strcmp((*at)->name, name) == 0)
    return *at;
  if (!create)
    return NULL;
  File *f = calloc(1, sizeof *f);
  if (!f)
    abort();
  f->name = copy(name, strlen(name));
  f->next = *at;
  *at = f;
  return f;
}
static bool remove_file(Shell *sh, const char *name) {
  for (File **at = &sh->files; *at; at = &(*at)->next)
    if (strcmp((*at)->name, name) == 0) {
      File *f = *at;
      *at = f->next;
      free(f->name);
      buf_free(&f->data);
      free(f);
      return true;
    }
  return false;
}

static void node_free(Node *n) {
  if (!n)
    return;
  if (n->kind == CMD) {
    for (int i = 0; i < n->u.cmd.argc; i++)
      free(n->u.cmd.argv[i]);
    free(n->u.cmd.argv);
    free(n->u.cmd.in);
    free(n->u.cmd.out);
  } else {
    node_free(n->u.two.left);
    node_free(n->u.two.right);
  }
  free(n);
}

typedef struct {
  const char *p;
  const Shell *sh;
  const char *error;
} Parser;

static void skip(Parser *ps) {
  while (*ps->p == ' ')
    ps->p++;
}

static char *word(Parser *ps) {
  Buf b = {0};
  skip(ps);
  bool any = false;
  while (*ps->p && !strchr(" |;&<>", *ps->p)) {
    any = true;
    if (*ps->p == '\'') {
      const char *end = strchr(ps->p + 1, '\'');
      if (!end) {
        ps->error = "no closing quote";
        buf_free(&b);
        return NULL;
      }
      buf_add(&b, ps->p + 1, (size_t)(end - ps->p - 1));
      ps->p = end + 1;
    } else if (*ps->p == '$') {
      const char *start = ++ps->p;
      while (isalnum((unsigned char)*ps->p) || *ps->p == '_')
        ps->p++;
      char *name = copy(start, (size_t)(ps->p - start));
      buf_str(&b, get(ps->sh, name));
      free(name);
    } else {
      buf_add(&b, ps->p++, 1);
    }
  }
  if (!any) {
    ps->error = "a word is missing";
    return NULL;
  }
  if (!b.data)
    buf_add(&b, "", 0);
  return b.data;
}

static Node *node_new(Kind kind) {
  Node *n = calloc(1, sizeof *n);
  if (!n)
    abort();
  n->kind = kind;
  return n;
}

static Node *command(Parser *ps) {
  Node *n = node_new(CMD);
  for (;;) {
    skip(ps);
    if (*ps->p == '<' || *ps->p == '>') {
      bool out = *ps->p++ == '>';
      bool append = false;
      if (out && *ps->p == '>') {
        append = true;
        ps->p++;
      }
      char *name = word(ps);
      if (!name)
        goto fail;
      if (out) {
        free(n->u.cmd.out);
        n->u.cmd.out = name;
        n->u.cmd.append = append;
      } else {
        free(n->u.cmd.in);
        n->u.cmd.in = name;
      }
      continue;
    }
    if (!*ps->p || strchr("|;&", *ps->p))
      break;
    char *w = word(ps);
    if (!w)
      goto fail;
    char **argv =
        realloc(n->u.cmd.argv, (size_t)(n->u.cmd.argc + 1) * sizeof *argv);
    if (!argv)
      abort();
    argv[n->u.cmd.argc++] = w;
    n->u.cmd.argv = argv;
  }
  if (n->u.cmd.argc)
    return n;
  ps->error = "a command is missing";
fail:
  node_free(n);
  return NULL;
}

static Node *join(Kind kind, Node *left, Node *right) {
  Node *n = node_new(kind);
  n->u.two.left = left;
  n->u.two.right = right;
  return n;
}

static Node *pipeline(Parser *ps) {
  Node *left = command(ps);
  while (left && (skip(ps), *ps->p == '|')) {
    ps->p++;
    Node *right = command(ps);
    if (!right) {
      node_free(left);
      return NULL;
    }
    left = join(PIPE, left, right);
  }
  return left;
}

static Node *list(Parser *ps) {
  Node *left = pipeline(ps);
  while (left) {
    skip(ps);
    Kind kind;
    if (*ps->p == ';') {
      kind = SEQ;
      ps->p++;
    } else if (ps->p[0] == '&' && ps->p[1] == '&') {
      kind = AND;
      ps->p += 2;
    } else {
      break;
    }
    Node *right = pipeline(ps);
    if (!right) {
      node_free(left);
      return NULL;
    }
    left = join(kind, left, right);
  }
  return left;
}

static int builtin(Shell *sh, char **argv, int argc, const Buf *in, Buf *out) {
  const char *name = argv[0];
  if (strcmp(name, "echo") == 0) {
    for (int i = 1; i < argc; i++) {
      if (i > 1)
        buf_str(out, " ");
      buf_str(out, argv[i]);
    }
    buf_str(out, "\n");
    return 0;
  }
  if (strcmp(name, "cat") == 0) {
    if (argc == 1 && in->data)
      buf_add(out, in->data, in->len);
    for (int i = 1; i < argc; i++) {
      File *f = open_file(sh, argv[i], false);
      if (!f)
        return 1;
      if (f->data.data)
        buf_add(out, f->data.data, f->data.len);
    }
    return 0;
  }
  if (strcmp(name, "upper") == 0) {
    for (size_t i = 0; i < in->len; i++) {
      char c = (char)toupper((unsigned char)in->data[i]);
      buf_add(out, &c, 1);
    }
    return 0;
  }
  if (strcmp(name, "grep") == 0 && argc == 2) {
    int found = 1;
    for (size_t i = 0; i < in->len;) {
      const char *line = in->data + i;
      const char *end = memchr(line, '\n', in->len - i);
      size_t len = end ? (size_t)(end - line) + 1 : in->len - i;
      char *text = copy(line, len);
      if (strstr(text, argv[1])) {
        buf_str(out, text);
        found = 0;
      }
      free(text);
      i += len;
    }
    return found;
  }
  if (strcmp(name, "rm") == 0 && argc == 2)
    return remove_file(sh, argv[1]) ? 0 : 1;
  if (strcmp(name, "ls") == 0) {
    for (const File *f = sh->files; f; f = f->next) {
      buf_str(out, f->name);
      buf_str(out, "\n");
    }
    return 0;
  }
  char *equals = strchr(argv[0], '=');
  if (equals && equals != argv[0]) {
    char *key = copy(argv[0], (size_t)(equals - argv[0]));
    set(sh, key, equals + 1);
    free(key);
    return 0;
  }
  buf_str(out, name);
  buf_str(out, ": not found\n");
  return 127;
}

static int run(Shell *sh, Node *n, const Buf *in, Buf *out) {
  switch (n->kind) {
  case PIPE: {
    Buf between = {0};
    run(sh, n->u.two.left, in, &between);
    int status = run(sh, n->u.two.right, &between, out);
    buf_free(&between);
    return status;
  }
  case SEQ:
    run(sh, n->u.two.left, in, out);
    return run(sh, n->u.two.right, in, out);
  case AND: {
    int status = run(sh, n->u.two.left, in, out);
    return status ? status : run(sh, n->u.two.right, in, out);
  }
  case CMD:
    break;
  }
  const Buf *input = in;
  if (n->u.cmd.in) {
    File *f = open_file(sh, n->u.cmd.in, false);
    if (!f) {
      buf_str(out, "no such file\n");
      return 1;
    }
    input = &f->data;
  }
  Buf mine = {0};
  int status = builtin(sh, n->u.cmd.argv, n->u.cmd.argc, input,
                       n->u.cmd.out ? &mine : out);
  if (n->u.cmd.out) {
    File *f = open_file(sh, n->u.cmd.out, true);
    if (!n->u.cmd.append)
      buf_free(&f->data);
    if (mine.data)
      buf_add(&f->data, mine.data, mine.len);
    buf_free(&mine);
  }
  return status;
}

static void eval(Shell *sh, const char *line) {
  Parser ps = {.p = line, .sh = sh};
  printf("$ %s\n", line);
  Node *n = list(&ps);
  if (n && *ps.p) {
    ps.error = "unexpected text";
    node_free(n);
    n = NULL;
  }
  if (!n) {
    printf("error: %s\n", ps.error);
    return;
  }
  Buf none = {0}, out = {0};
  sh->status = run(sh, n, &none, &out);
  if (out.data)
    fputs(out.data, stdout);
  if (sh->status)
    printf("[%d]\n", sh->status);
  buf_free(&out);
  node_free(n);
}

int main(void) {
  Shell sh = {0};
  eval(&sh, "echo hello world");
  eval(&sh, "name=Ada");
  eval(&sh, "echo $name > who; echo 'a  b' >> who; echo Bob >> who");
  eval(&sh, "cat who | grep b | upper");
  eval(&sh, "cat < who > copy && ls");
  eval(&sh, "cat missing && echo no");
  eval(&sh, "echo x | ; ls");
  eval(&sh, "echo 'open");
  eval(&sh, "name=Grace; echo $name");
  eval(&sh, "echo $name$name | upper | cat >> copy; cat copy");
  eval(&sh, "rm who; ls; rm who; frob");
  while (sh.files)
    remove_file(&sh, sh.files->name);
  while (sh.vars) {
    Var *next = sh.vars->next;
    free(sh.vars->name);
    free(sh.vars->value);
    free(sh.vars);
    sh.vars = next;
  }
  return 0;
}
