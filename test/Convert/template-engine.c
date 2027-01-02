// Templates with variables in scopes, loops, filters and includes, compiled
// to lists of nodes.
// RUN: %convert %s
#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct value {
  enum { V_NONE, V_STR, V_LIST } kind;
  union {
    char *str;
    struct {
      struct value *items;
      size_t n;
    } list;
  } u;
} value;
typedef struct filter {
  struct filter *next;
  char name[12];
  int arg;
} filter;
typedef struct node {
  struct node *next;
  enum { N_TEXT, N_VAR, N_FOR, N_IF, N_INCLUDE } kind;
  char *text;
  char *var;
  filter *filters;
  struct node *body, *other;
} node;
typedef struct scope {
  const struct scope *up;
  const char *name;
  const value *v;
} scope;
typedef struct named {
  char *name;
  value v;
} named;
typedef struct buf {
  char *at;
  size_t n, cap;
} buf;
typedef struct engine {
  named *vars;
  size_t n_vars;
  struct part {
    struct part *next;
    char *name;
    node *nodes;
  } *parts;
  int depth;
} engine;

static void *must(void *p) {
  if (!p) {
    perror("template");
    exit(1);
  }
  return p;
}
static char *span(const char *s, size_t n) {
  char *p = must(malloc(n + 1));
  memcpy(p, s, n);
  p[n] = 0;
  return p;
}
static void put(buf *b, const char *s, size_t n) {
  if (b->n + n + 1 > b->cap) {
    size_t cap = b->cap ? b->cap : 32;
    while (cap < b->n + n + 1)
      cap *= 2;
    b->at = must(realloc(b->at, cap));
    b->cap = cap;
  }
  memcpy(b->at + b->n, s, n);
  b->n += n;
  b->at[b->n] = 0;
}
static void value_clear(value *v) {
  switch (v->kind) {
  case V_STR:
    free(v->u.str);
    break;
  case V_LIST:
    for (size_t i = 0; i < v->u.list.n; i++)
      value_clear(&v->u.list.items[i]);
    free(v->u.list.items);
    break;
  case V_NONE:
    break;
  }
  *v = (value){V_NONE};
}
static void nodes_free(node *n) {
  while (n) {
    node *next = n->next;
    nodes_free(n->body);
    nodes_free(n->other);
    for (filter *f = n->filters; f;) {
      filter *after = f->next;
      free(f);
      f = after;
    }
    free(n->text);
    free(n->var);
    free(n);
    n = next;
  }
}
static value text_value(const char *s) {
  value v = {V_STR};
  v.u.str = span(s, strlen(s));
  return v;
}
static value split_value(const char *s, char by) {
  value v = {V_LIST};
  while (1) {
    const char *end = strchr(s, by);
    size_t n = end ? (size_t)(end - s) : strlen(s);
    v.u.list.items =
        must(realloc(v.u.list.items, (v.u.list.n + 1) * sizeof(value)));
    value *to = &v.u.list.items[v.u.list.n++];
    to->kind = V_STR;
    to->u.str = span(s, n);
    if (!end)
      return v;
    s = end + 1;
  }
}
static void set(engine *e, const char *name, value v) {
  for (size_t i = 0; i < e->n_vars; i++)
    if (strcmp(e->vars[i].name, name) == 0) {
      value_clear(&e->vars[i].v);
      e->vars[i].v = v;
      return;
    }
  e->vars = must(realloc(e->vars, (e->n_vars + 1) * sizeof *e->vars));
  e->vars[e->n_vars++] = (named){span(name, strlen(name)), v};
}
static const value *lookup(const engine *e, const scope *s, const char *name) {
  for (; s; s = s->up)
    if (strcmp(s->name, name) == 0)
      return s->v;
  for (size_t i = 0; i < e->n_vars; i++)
    if (strcmp(e->vars[i].name, name) == 0)
      return &e->vars[i].v;
  return NULL;
}
static const char *skip(const char *s) {
  while (isspace((unsigned char)*s))
    s++;
  return s;
}
static char *word(const char **s) {
  *s = skip(*s);
  size_t n = 0;
  while (isalnum((unsigned char)(*s)[n]) || (*s)[n] == '_')
    n++;
  char *w = span(*s, n);
  *s += n;
  return w;
}
/* Compiles up to {% end %}, {% else %} or the end; `*s` is after that. */
static node *compile(const char **s, char *stop, size_t size) {
  node *head = NULL, **tail = &head;
  *stop = 0;
  while (**s) {
    const char *tag = strchr(*s, '{');
    while (tag && tag[1] != '{' && tag[1] != '%')
      tag = strchr(tag + 1, '{');
    size_t n = tag ? (size_t)(tag - *s) : strlen(*s);
    if (n) {
      node *t = must(calloc(1, sizeof *t));
      t->kind = N_TEXT;
      t->text = span(*s, n);
      *tail = t;
      tail = &t->next;
      *s += n;
      continue;
    }
    bool is_var = tag[1] == '{';
    *s += 2;
    char *w = word(s);
    if (!is_var && (strcmp(w, "end") == 0 || strcmp(w, "else") == 0)) {
      snprintf(stop, size, "%s", w);
      free(w);
      *s = strstr(*s, "%}");
      *s = *s ? *s + 2 : "";
      return head;
    }
    node *t = must(calloc(1, sizeof *t));
    *tail = t;
    tail = &t->next;
    if (is_var) {
      t->kind = N_VAR;
      t->var = w;
      filter **f = &t->filters;
      while (*(*s = skip(*s)) == '|') {
        ++*s;
        char *name = word(s);
        *f = must(calloc(1, sizeof **f));
        snprintf((*f)->name, sizeof(*f)->name, "%s", name);
        free(name);
        if (**s == ':')
          (*f)->arg = (int)strtol(*s + 1, (char **)s, 10);
        f = &(*f)->next;
      }
      *s = strstr(*s, "}}");
      *s = *s ? *s + 2 : "";
      continue;
    }
    char inner[8];
    if (strcmp(w, "for") == 0) {
      t->kind = N_FOR;
      t->text = word(s);
      free(word(s)); /* in */
      t->var = word(s);
    } else if (strcmp(w, "if") == 0) {
      t->kind = N_IF;
      t->var = word(s);
    } else {
      t->kind = N_INCLUDE;
      t->var = word(s);
    }
    free(w);
    *s = strstr(*s, "%}");
    *s = *s ? *s + 2 : "";
    if (t->kind != N_INCLUDE) {
      t->body = compile(s, inner, sizeof inner);
      if (strcmp(inner, "else") == 0)
        t->other = compile(s, inner, sizeof inner);
    }
  }
  return head;
}
static char *apply(const filter *f, char *s) {
  for (; f; f = f->next) {
    if (strcmp(f->name, "upper") == 0) {
      for (char *c = s; *c; c++)
        *c = (char)toupper((unsigned char)*c);
    } else if (strcmp(f->name, "cut") == 0) {
      if (strlen(s) > (size_t)f->arg)
        s[f->arg] = 0;
    } else if (strcmp(f->name, "repeat") == 0) {
      size_t n = strlen(s);
      char *r = must(malloc(n * (size_t)f->arg + 1));
      for (int i = 0; i < f->arg; i++)
        memcpy(r + (size_t)i * n, s, n);
      r[n * (size_t)f->arg] = 0;
      free(s);
      s = r;
    }
  }
  return s;
}
static void render(engine *e, const node *n, const scope *sc, buf *out) {
  if (e->depth > 8)
    return;
  e->depth++;
  for (; n; n = n->next)
    switch (n->kind) {
    case N_TEXT:
      put(out, n->text, strlen(n->text));
      break;
    case N_VAR: {
      const value *v = lookup(e, sc, n->var);
      if (!v || v->kind != V_STR)
        break;
      char *s = apply(n->filters, span(v->u.str, strlen(v->u.str)));
      put(out, s, strlen(s));
      free(s);
      break;
    }
    case N_FOR: {
      const value *v = lookup(e, sc, n->var);
      if (!v || v->kind != V_LIST || v->u.list.n == 0) {
        render(e, n->other, sc, out);
        break;
      }
      for (size_t i = 0; i < v->u.list.n; i++) {
        scope in = {sc, n->text, &v->u.list.items[i]};
        render(e, n->body, &in, out);
      }
      break;
    }
    case N_IF: {
      const value *v = lookup(e, sc, n->var);
      render(e, v && v->kind != V_NONE ? n->body : n->other, sc, out);
      break;
    }
    case N_INCLUDE:
      for (const struct part *p = e->parts; p; p = p->next)
        if (strcmp(p->name, n->var) == 0)
          render(e, p->nodes, sc, out);
      break;
    }
  e->depth--;
}
static void define(engine *e, const char *name, const char *text) {
  struct part *p = must(calloc(1, sizeof *p));
  char stop[8];
  p->name = span(name, strlen(name));
  p->nodes = compile(&text, stop, sizeof stop);
  p->next = e->parts;
  e->parts = p;
}
static void engine_free(engine *e) {
  while (e->parts) {
    struct part *p = e->parts;
    e->parts = p->next;
    nodes_free(p->nodes);
    free(p->name);
    free(p);
  }
  for (size_t i = 0; i < e->n_vars; i++) {
    free(e->vars[i].name);
    value_clear(&e->vars[i].v);
  }
  free(e->vars);
}

int main(void) {
  engine e = {0};
  set(&e, "title", text_value("the list"));
  set(&e, "names", split_value("ann,bob,cyd", ','));
  set(&e, "none", (value){V_NONE});
  define(&e, "item",
         "<{{ n | upper | cut:2 }}{% if none %}!{% else %}?{% end %}>");
  define(&e, "main",
         "{{ title|upper }}: {% for n in names %}{% include item %} {% end "
         "%}{% for q in zip %}{% else %}no zip{% end %} {{ title | cut:3 | "
         "repeat:2 }}.");
  define(&e, "deep", "x{% include deep %}");
  buf b = {0};
  char stop[8];
  const char *text = "{% include main %} {% include deep %}";
  node *top = compile(&text, stop, sizeof stop);
  render(&e, top, NULL, &b);
  puts(b.at);
  set(&e, "names", text_value("only"));
  set(&e, "title", text_value("z"));
  b.n = 0;
  render(&e, top, NULL, &b);
  puts(b.at);
  nodes_free(top);
  free(b.at);
  engine_free(&e);
  return 0;
}
