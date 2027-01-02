// A preprocessor: macros with parameters, conditionals and includes, over
// lists of tokens.
// RUN: %convert %s
#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct token {
  struct token *next;
  char *text;
  bool space, name;
} token;
typedef struct macro {
  struct macro *next;
  char *name;
  char **params;
  int n_params; /* -1: no list */
  token *body;
  bool busy;
} macro;
typedef struct file {
  const char *name, *text;
} file;
typedef struct state {
  macro *macros;
  const file *files;
  size_t n_files;
  int depth, skipping;
  char *out;
  size_t len, cap;
} state;

static void *check(void *p) {
  if (!p) {
    fputs("out of memory\n", stderr);
    exit(1);
  }
  return p;
}
static void emit(state *st, const char *s) {
  size_t n = strlen(s);
  if (st->len + n + 1 > st->cap) {
    st->cap = (st->len + n + 1) * 2;
    st->out = check(realloc(st->out, st->cap));
  }
  memcpy(st->out + st->len, s, n + 1);
  st->len += n;
}
static token *token_make(const char *s, size_t n, bool space) {
  token *t = check(calloc(1, sizeof *t));
  t->text = check(strndup(s, n));
  t->space = space;
  t->name = isalpha((unsigned char)*s) || *s == '_';
  return t;
}
static void tokens_free(token *t) {
  while (t) {
    token *next = t->next;
    free(t->text);
    free(t);
    t = next;
  }
}
static token *scan(const char *s, size_t n) {
  token *list = NULL, **end = &list;
  size_t i = 0;
  while (i < n) {
    bool space = false;
    while (i < n && isspace((unsigned char)s[i])) {
      space = true;
      i++;
    }
    if (i == n)
      break;
    size_t from = i;
    if (isalnum((unsigned char)s[i]) || s[i] == '_')
      while (i < n && (isalnum((unsigned char)s[i]) || s[i] == '_'))
        i++;
    else
      i++;
    *end = token_make(s + from, i - from, space);
    end = &(*end)->next;
  }
  return list;
}
static token *copy_of(const token *t) {
  token *list = NULL, **end = &list;
  for (; t; t = t->next) {
    *end = token_make(t->text, strlen(t->text), t->space);
    end = &(*end)->next;
  }
  return list;
}
static macro *lookup(state *st, const char *name) {
  for (macro *m = st->macros; m; m = m->next)
    if (!strcmp(m->name, name))
      return m;
  return NULL;
}
static void macro_free(macro *m) {
  for (int i = 0; i < m->n_params; i++)
    free(m->params[i]);
  free(m->params);
  tokens_free(m->body);
  free(m->name);
  free(m);
}
static bool undefine(state *st, const char *name) {
  for (macro **at = &st->macros; *at; at = &(*at)->next)
    if (!strcmp((*at)->name, name)) {
      macro *gone = *at;
      *at = gone->next;
      macro_free(gone);
      return true;
    }
  return false;
}
static void define(state *st, token *t) {
  if (!t || !t->name) {
    tokens_free(t);
    return;
  }
  undefine(st, t->text);
  macro *m = check(calloc(1, sizeof *m));
  m->name = check(strdup(t->text));
  m->n_params = -1;
  token *rest = t->next;
  t->next = NULL;
  tokens_free(t);
  if (rest && !rest->space && !strcmp(rest->text, "(")) {
    m->n_params = 0;
    while (rest && strcmp(rest->text, ")")) {
      if (rest->name) {
        m->params = check(
            realloc(m->params, (size_t)(m->n_params + 1) * sizeof *m->params));
        m->params[m->n_params++] = check(strdup(rest->text));
      }
      token *gone = rest;
      rest = rest->next;
      gone->next = NULL;
      tokens_free(gone);
    }
    if (rest) {
      token *gone = rest;
      rest = rest->next;
      gone->next = NULL;
      tokens_free(gone);
    }
  }
  m->body = rest;
  m->next = st->macros;
  st->macros = m;
}
static token *expand(state *st, token *in);
/* Takes the arguments out of `*at`, behind a '('. */
static int arguments(token **at, token **args, int max) {
  int n = 0, depth = 0;
  token *open = *at;
  *at = open->next;
  open->next = NULL;
  tokens_free(open);
  args[0] = NULL;
  token **end = &args[0];
  while (*at) {
    token *t = *at;
    *at = t->next;
    t->next = NULL;
    bool last = !strcmp(t->text, ")") && depth == 0;
    if (last || (!strcmp(t->text, ",") && depth == 0 && n + 1 < max)) {
      tokens_free(t);
      n++;
      if (last)
        return n;
      args[n] = NULL;
      end = &args[n];
      continue;
    }
    depth += !strcmp(t->text, "(") - !strcmp(t->text, ")");
    *end = t;
    end = &t->next;
  }
  return n + 1;
}
static token *replace(state *st, macro *m, token **at) {
  token *args[8] = {NULL};
  int n = 0;
  if (m->n_params >= 0)
    n = arguments(at, args, 8);
  token *list = NULL, **end = &list;
  for (const token *b = m->body; b; b = b->next) {
    int k = 0;
    while (k < m->n_params && strcmp(b->text, m->params[k]))
      k++;
    token *part = k < m->n_params
                      ? copy_of(k < n ? args[k] : NULL)
                      : token_make(b->text, strlen(b->text), b->space);
    if (part)
      part->space = b->space;
    *end = part;
    while (*end)
      end = &(*end)->next;
  }
  for (int i = 0; i < 8; i++)
    tokens_free(args[i]);
  m->busy = true;
  list = expand(st, list);
  m->busy = false;
  return list;
}
static token *expand(state *st, token *in) {
  token *out = NULL, **end = &out;
  while (in) {
    token *t = in;
    in = t->next;
    t->next = NULL;
    macro *m = t->name ? lookup(st, t->text) : NULL;
    if (m && !m->busy && (m->n_params < 0 || (in && !strcmp(in->text, "(")))) {
      token *made = replace(st, m, &in);
      if (made)
        made->space = t->space;
      tokens_free(t);
      *end = made;
    } else {
      *end = t;
    }
    while (*end)
      end = &(*end)->next;
  }
  return out;
}
static void process(state *st, const char *name) {
  const char *text = NULL;
  for (size_t i = 0; i < st->n_files; i++)
    if (!strcmp(st->files[i].name, name))
      text = st->files[i].text;
  if (!text || st->depth > 4) {
    emit(st, "<no ");
    emit(st, name);
    emit(st, ">\n");
    return;
  }
  st->depth++;
  while (*text) {
    size_t n = strcspn(text, "\n");
    token *t = scan(text, n);
    text += n + (text[n] != 0);
    if (t && !strcmp(t->text, "#") && t->next) {
      token *word = t->next;
      t->next = NULL;
      tokens_free(t);
      token *rest = word->next;
      word->next = NULL;
      if (!strcmp(word->text, "endif")) {
        if (st->skipping)
          st->skipping--;
      } else if (!strcmp(word->text, "ifdef") ||
                 !strcmp(word->text, "ifndef")) {
        bool have = rest && lookup(st, rest->text);
        if (st->skipping || have != !strcmp(word->text, "ifdef"))
          st->skipping++;
      } else if (!st->skipping && !strcmp(word->text, "define")) {
        define(st, rest);
        rest = NULL;
      } else if (!st->skipping && !strcmp(word->text, "undef") && rest) {
        undefine(st, rest->text);
      } else if (!st->skipping && !strcmp(word->text, "include") && rest) {
        process(st, rest->text);
      }
      tokens_free(word);
      tokens_free(rest);
      continue;
    }
    if (st->skipping) {
      tokens_free(t);
      continue;
    }
    t = expand(st, t);
    for (const token *each = t; each; each = each->next) {
      if (each->space && each != t)
        emit(st, " ");
      emit(st, each->text);
    }
    if (t)
      emit(st, "\n");
    tokens_free(t);
  }
  st->depth--;
}
int main(void) {
  static const file files[] = {
      {"main",
       "#include defs\nint a = MAX(1, (2, 3));\n#ifdef "
       "DEBUG\nlog(x);\n#endif\n#ifndef DEBUG\nTWICE(TWICE(y))\n#endif\n#undef "
       "SIZE\nchar b[SIZE];\n#include none\nself + SELF(1) SELF\n"},
      {"defs",
       "#ifndef DEFS\n#define DEFS\n#define SIZE 10\n#define MAX(a, b) ((a) > "
       "(b) ? (a) : (b))\n#define TWICE(x) x x\n#define self self + 1\n#define "
       "SELF(n) n SELF(n)\nint size = SIZE;\n#endif\n#include defs2"},
      {"defs2", "#include defs\n#define SIZE 11\nSIZE"},
  };
  state st = {.files = files, .n_files = sizeof files / sizeof files[0]};
  process(&st, "main");
  if (st.out)
    fputs(st.out, stdout);
  free(st.out);
  while (st.macros) {
    macro *m = st.macros;
    st.macros = m->next;
    macro_free(m);
  }
  return 0;
}
