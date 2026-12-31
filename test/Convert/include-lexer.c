// A tokenizer with an include stack: tokens refer to pooled text, one of
// them in the lexer itself (RFC 0049 amendment 38).
// RUN: %convert %s
#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct file {
  const char *name;
  const char *text;
};

static const struct file files[] = {
    {"main.x", "let a = 1;\ninclude \"lib.x\"\nprint a + b;\n"},
    {"lib.x", "let b = \"two\\n\"; // done\ninclude \"deep.x\"\n"},
    {"deep.x", "let c=0x1f;"},
    {"loop.x", "include \"loop.x\""},
};

enum kind { T_END, T_NAME, T_NUMBER, T_STRING, T_PUNCT, T_ERROR };

struct token {
  enum kind kind;
  const char *text;
  long number;
  const char *file;
  int line;
};

struct pooled {
  struct pooled *next;
  size_t length;
  char text[];
};

struct source {
  const struct file *file;
  const char *at;
  int line;
  struct source *includer;
};

struct lexer {
  struct source *top;
  int depth;
  struct pooled *pool[16];
  struct token ahead;
  bool has_ahead;
};

static unsigned hash(const char *text, size_t length) {
  unsigned h = 5381;
  for (size_t i = 0; i < length; i++)
    h = h * 33 + (unsigned char)text[i];
  return h;
}

static const char *pool(struct lexer *l, const char *text, size_t length) {
  struct pooled **slot = &l->pool[hash(text, length) % 16];
  for (struct pooled *p = *slot; p; p = p->next)
    if (p->length == length && memcmp(p->text, text, length) == 0)
      return p->text;
  struct pooled *p = malloc(sizeof *p + length + 1);
  if (!p)
    abort();
  p->length = length;
  memcpy(p->text, text, length);
  p->text[length] = '\0';
  p->next = *slot;
  *slot = p;
  return p->text;
}

static bool push(struct lexer *l, const char *name) {
  if (l->depth == 5)
    return false;
  for (size_t i = 0; i < sizeof files / sizeof files[0]; i++)
    if (strcmp(files[i].name, name) == 0) {
      struct source *s = malloc(sizeof *s);
      if (!s)
        return false;
      *s = (struct source){.file = &files[i],
                           .at = files[i].text,
                           .line = 1,
                           .includer = l->top};
      l->top = s;
      l->depth++;
      return true;
    }
  return false;
}

static void pop(struct lexer *l) {
  struct source *s = l->top;
  l->top = s->includer;
  l->depth--;
  free(s);
}

static struct token make(const struct lexer *l, enum kind kind,
                         const char *text) {
  return (struct token){.kind = kind,
                        .text = text,
                        .file = l->top ? l->top->file->name : "",
                        .line = l->top ? l->top->line : 0};
}

static void skip(struct source *s) {
  for (;;) {
    if (*s->at == '\n')
      s->line++;
    if (isspace((unsigned char)*s->at)) {
      s->at++;
    } else if (s->at[0] == '/' && s->at[1] == '/') {
      while (*s->at && *s->at != '\n')
        s->at++;
    } else {
      return;
    }
  }
}

static struct token read_string(struct lexer *l) {
  struct source *s = l->top;
  char buffer[64];
  size_t length = 0;
  for (s->at++; *s->at && *s->at != '"'; s->at++) {
    char c = *s->at;
    if (c == '\\') {
      c = *++s->at;
      if (c == '\0')
        return make(l, T_ERROR, "end of file in a string");
      if (c == 'n')
        c = '\n';
    }
    if (length + 1 < sizeof buffer)
      buffer[length++] = c;
  }
  if (*s->at == '\0')
    return make(l, T_ERROR, "end of file in a string");
  s->at++;
  return make(l, T_STRING, pool(l, buffer, length));
}

static struct token scan(struct lexer *l) {
  while (l->top) {
    struct source *s = l->top;
    skip(s);
    if (*s->at == '\0') {
      pop(l);
      continue;
    }
    if (*s->at == '"')
      return read_string(l);
    if (isdigit((unsigned char)*s->at)) {
      char *end;
      struct token t = make(l, T_NUMBER, "");
      t.number = strtol(s->at, &end, 0);
      s->at = end;
      return t;
    }
    if (isalpha((unsigned char)*s->at)) {
      const char *from = s->at;
      while (isalnum((unsigned char)*s->at))
        s->at++;
      return make(l, T_NAME, pool(l, from, (size_t)(s->at - from)));
    }
    return make(l, T_PUNCT, pool(l, s->at++, 1));
  }
  return make(l, T_END, "");
}

static struct token next(struct lexer *l) {
  if (l->has_ahead) {
    l->has_ahead = false;
    return l->ahead;
  }
  struct token t = scan(l);
  while (t.kind == T_NAME && strcmp(t.text, "include") == 0) {
    struct token name = scan(l);
    if (name.kind != T_STRING || !push(l, name.text))
      return make(l, T_ERROR, "cannot include");
    t = scan(l);
  }
  return t;
}

static struct token peek(struct lexer *l) {
  if (!l->has_ahead) {
    l->ahead = next(l);
    l->has_ahead = true;
  }
  return l->ahead;
}

static void finish(struct lexer *l) {
  while (l->top)
    pop(l);
  for (int i = 0; i < 16; i++)
    while (l->pool[i]) {
      struct pooled *p = l->pool[i];
      l->pool[i] = p->next;
      free(p);
    }
}

static void run(const char *name) {
  struct lexer l = {0};
  if (!push(&l, name))
    return;
  const char *first = NULL;
  int same = 0;
  for (;;) {
    struct token t = next(&l);
    if (t.kind == T_END)
      break;
    if (t.kind == T_NAME) {
      if (!first)
        first = t.text;
      same += first == t.text;
    }
    printf("%s:%d %d ", t.file, t.line, (int)t.kind);
    if (t.kind == T_NUMBER)
      printf("%ld", t.number);
    else
      printf("%s", t.text);
    printf(peek(&l).kind == T_PUNCT ? " ." : "\n");
    if (peek(&l).kind == T_PUNCT)
      puts("");
    if (t.kind == T_ERROR)
      break;
  }
  printf("'%s' %d times\n", first ? first : "", same);
  finish(&l);
}

int main(void) {
  run("main.x");
  run("loop.x");
}
