// A macro preprocessor: #define with parameters, #undef,
// #ifdef/#else/#endif, nested expansion without recursion.
// RUN: %convert %s
#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
enum { BUCKETS = 16, DEEP = 16 };
struct macro {
  struct macro *next;
  char *name, *body;
  char **params;
  int nparams;
  bool busy;
};
struct text {
  char *data;
  size_t len, cap;
};
struct pre {
  struct macro *table[BUCKETS];
  bool active[DEEP];
  int depth;
  int errors;
};
static void add(struct text *t, const char *s, size_t n) {
  if (t->len + n + 1 > t->cap) {
    size_t cap = (t->len + n + 1) * 2;
    char *p = realloc(t->data, cap);
    if (!p)
      abort();
    t->data = p;
    t->cap = cap;
  }
  memcpy(t->data + t->len, s, n);
  t->len += n;
  t->data[t->len] = '\0';
}
static unsigned hash(const char *s, size_t n) {
  unsigned h = 5381;
  while (n--)
    h = h * 33 + (unsigned char)*s++;
  return h % BUCKETS;
}
static struct macro *lookup(struct pre *p, const char *s, size_t n) {
  for (struct macro *m = p->table[hash(s, n)]; m; m = m->next)
    if (strlen(m->name) == n && memcmp(m->name, s, n) == 0)
      return m;
  return NULL;
}
static void macro_free(struct macro *m) {
  for (int i = 0; i < m->nparams; i++)
    free(m->params[i]);
  free(m->params);
  free(m->name);
  free(m->body);
  free(m);
}
static void undefine(struct pre *p, const char *s, size_t n) {
  struct macro **at = &p->table[hash(s, n)];
  while (*at) {
    struct macro *m = *at;
    if (strlen(m->name) == n && !memcmp(m->name, s, n)) {
      *at = m->next;
      macro_free(m);
      return;
    }
    at = &m->next;
  }
}
static size_t word(const char *s) {
  size_t n = 0;
  if (!isalpha((unsigned char)s[0]) && s[0] != '_')
    return 0;
  while (isalnum((unsigned char)s[n]) || s[n] == '_')
    n++;
  return n;
}
static const char *blanks(const char *s) {
  while (*s == ' ' || *s == '\t')
    s++;
  return s;
}
static void define(struct pre *p, const char *s) {
  size_t n = word(s);
  if (!n) {
    p->errors++;
    return;
  }
  undefine(p, s, n);
  struct macro *m = calloc(1, sizeof *m);
  if (!m)
    abort();
  m->name = strndup(s, n);
  m->nparams = 0;
  s += n;
  if (*s == '(') {
    s++;
    for (;;) {
      s = blanks(s);
      n = word(s);
      if (!n)
        break;
      char **more = realloc(m->params, (size_t)(m->nparams + 1) * sizeof *more);
      if (!more)
        abort();
      m->params = more;
      m->params[m->nparams++] = strndup(s, n);
      s = blanks(s + n);
      if (*s != ',')
        break;
      s++;
    }
    if (*s == ')')
      s++;
    else
      p->errors++;
  }
  m->body = strdup(blanks(s));
  unsigned h = hash(m->name, strlen(m->name));
  m->next = p->table[h];
  p->table[h] = m;
}
static void expand(struct pre *p, const char *s, struct text *out);
static const char *call(struct pre *p, struct macro *m, const char *s,
                        struct text *out) {
  struct text *args = calloc((size_t)m->nparams + 1, sizeof *args);
  if (!args)
    abort();
  int count = 0, nest = 0;
  s++;
  const char *from = s;
  for (; *s; s++) {
    if (*s == '(')
      nest++;
    else if ((*s == ',' && !nest) || (*s == ')' && nest-- == 0)) {
      if (count < m->nparams) {
        char *raw = strndup(from, (size_t)(s - from));
        if (!raw)
          abort();
        expand(p, blanks(raw), &args[count]);
        free(raw);
      }
      count++;
      from = s + 1;
      if (*s == ')')
        break;
    }
  }
  if (*s == ')')
    s++;
  if (count != m->nparams)
    p->errors++;
  struct text whole = {0};
  for (const char *b = m->body; *b;) {
    size_t n = word(b);
    if (!n) {
      add(&whole, b++, 1);
      continue;
    }
    int i = 0;
    while (i < m->nparams &&
           (strlen(m->params[i]) != n || memcmp(m->params[i], b, n)))
      i++;
    if (i < m->nparams) {
      if (args[i].data)
        add(&whole, args[i].data, args[i].len);
    } else
      add(&whole, b, n);
    b += n;
  }
  m->busy = true;
  if (whole.data)
    expand(p, whole.data, out);
  m->busy = false;
  free(whole.data);
  for (int i = 0; i < m->nparams; i++)
    free(args[i].data);
  free(args);
  return s;
}
static void expand(struct pre *p, const char *s, struct text *out) {
  while (*s) {
    size_t n = word(s);
    if (!n) {
      add(out, s++, 1);
      continue;
    }
    struct macro *m = lookup(p, s, n);
    if (!m || m->busy || (m->nparams && s[n] != '(')) {
      add(out, s, n);
      s += n;
    } else if (m->nparams) {
      s = call(p, m, s + n, out);
    } else {
      m->busy = true;
      expand(p, m->body, out);
      m->busy = false;
      s += n;
    }
  }
}
static bool live(const struct pre *p) {
  for (int i = 0; i < p->depth; i++)
    if (!p->active[i])
      return false;
  return true;
}
static void line(struct pre *p, const char *s, struct text *out) {
  if (*s != '#') {
    if (live(p)) {
      expand(p, s, out);
      add(out, "\n", 1);
    }
    return;
  }
  s = blanks(s + 1);
  size_t n = word(s);
  const char *rest = blanks(s + n);
  if (n == 5 && !memcmp(s, "ifdef", 5)) {
    if (p->depth < DEEP)
      p->active[p->depth++] = lookup(p, rest, word(rest)) != NULL;
  } else if (n == 4 && !memcmp(s, "else", 4)) {
    if (p->depth)
      p->active[p->depth - 1] = !p->active[p->depth - 1];
    else
      p->errors++;
  } else if (n == 5 && !memcmp(s, "endif", 5)) {
    if (p->depth)
      p->depth--;
    else
      p->errors++;
  } else if (live(p)) {
    if (n == 6 && !memcmp(s, "define", 6))
      define(p, rest);
    else if (n == 5 && !memcmp(s, "undef", 5))
      undefine(p, rest, word(rest));
    else
      p->errors++;
  }
}
int main(void) {
  static const char *const source[] = {
      "#define N 10",
      "#define MAX(a, b) ((a) > (b) ? (a) : (b))",
      "#define TWICE(x) MAX(x, x) + N",
      "int v = MAX(N, f(1, 2));",
      "int w = TWICE(q);",
      "#ifdef N",
      "int n = N;",
      "#else",
      "int none;",
      "#endif",
      "#undef N",
      "#ifdef N",
      "int again = N;",
      "#else",
      "int gone = N;",
      "#endif",
      "#define LOOP LOOP + 1",
      "LOOP",
      "#define N 20",
      "N N TWICE",
      "#bogus",
      "MAX(1)"};
  struct pre p = {0};
  struct text out = {0};
  for (size_t i = 0; i < sizeof source / sizeof *source; i++)
    line(&p, source[i], &out);
  fputs(out.data, stdout);
  printf("%d errors\n", p.errors);
  free(out.data);
  for (int i = 0; i < BUCKETS; i++)
    while (p.table[i]) {
      struct macro *m = p.table[i];
      p.table[i] = m->next;
      macro_free(m);
    }
}
