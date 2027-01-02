// A syntax tree that keeps every character: its nodes are replaced and
// taken out by their links back, also while a loop walks the list (RFC
// 0043, amendments 336 to 340; RFC 0061, amendment 94).
// RUN: %convert %s
#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum syntax { FILE_, LET, EXPR, PAREN, NAME, NUMBER, OP, SPACE, ERROR };
static const char *const names[] = {"file",   "let", "expr",  "paren", "name",
                                    "number", "op",  "space", "error"};
struct syn {
  enum syntax kind;
  char *text;               /* a token's */
  struct syn *first, *last; /* a node's */
  struct syn *next, *prev, *parent;
  size_t length;
};
struct lexer {
  const char *text;
  size_t at;
};

static struct syn *syn_new(enum syntax kind) {
  struct syn *s = calloc(1, sizeof *s);
  if (!s)
    abort();
  s->kind = kind;
  return s;
}
static struct syn *token(enum syntax kind, const char *text, size_t length) {
  struct syn *s = syn_new(kind);
  s->text = malloc(length + 1);
  if (!s->text)
    abort();
  memcpy(s->text, text, length);
  s->text[length] = '\0';
  s->length = length;
  return s;
}
static void syn_free(struct syn *s) {
  if (!s)
    return;
  struct syn *c = s->first;
  while (c) {
    struct syn *next = c->next;
    syn_free(c);
    c = next;
  }
  free(s->text);
  free(s);
}
static void grow(struct syn *s, long by) {
  for (; s; s = s->parent)
    s->length = (size_t)((long)s->length + by);
}
static void syn_append(struct syn *parent, struct syn *child) {
  child->parent = parent;
  child->prev = parent->last;
  if (parent->last)
    parent->last->next = child;
  else
    parent->first = child;
  parent->last = child;
  grow(parent, (long)child->length);
}
static struct syn *syn_detach(struct syn *s) {
  struct syn *p = s->parent;
  if (!p)
    return NULL;
  if (s->prev)
    s->prev->next = s->next;
  else
    p->first = s->next;
  if (s->next)
    s->next->prev = s->prev;
  else
    p->last = s->prev;
  grow(p, -(long)s->length);
  s->parent = s->prev = s->next = NULL;
  return s;
}
static void syn_replace(struct syn *old, struct syn *with) {
  struct syn *p = old->parent;
  with->parent = p;
  with->prev = old->prev;
  with->next = old->next;
  if (old->prev)
    old->prev->next = with;
  else
    p->first = with;
  if (old->next)
    old->next->prev = with;
  else
    p->last = with;
  grow(p, (long)with->length - (long)old->length);
  old->parent = old->prev = old->next = NULL;
  syn_free(old);
}
static enum syntax peek(const struct lexer *l, size_t *length) {
  const char *s = l->text + l->at;
  size_t n = 0;
  if (!*s) {
    *length = 0;
    return ERROR;
  }
  if (isspace((unsigned char)*s)) {
    while (isspace((unsigned char)s[n]))
      n++;
    *length = n;
    return SPACE;
  }
  if (isalpha((unsigned char)*s)) {
    while (isalnum((unsigned char)s[n]))
      n++;
    *length = n;
    return NAME;
  }
  if (isdigit((unsigned char)*s)) {
    while (isdigit((unsigned char)s[n]))
      n++;
    *length = n;
    return NUMBER;
  }
  *length = 1;
  return strchr("+-*/=();", *s) ? OP : ERROR;
}
static void bump(struct lexer *l, struct syn *into) {
  size_t n;
  enum syntax kind = peek(l, &n);
  if (n == 0)
    return;
  syn_append(into, token(kind, l->text + l->at, n));
  l->at += n;
}
static void trivia(struct lexer *l, struct syn *into) {
  size_t n;
  while (peek(l, &n) == SPACE)
    bump(l, into);
}
static bool at(const struct lexer *l, char c) { return l->text[l->at] == c; }
static void expression(struct lexer *l, struct syn *into);
static void primary(struct lexer *l, struct syn *into) {
  trivia(l, into);
  if (at(l, '(')) {
    struct syn *p = syn_new(PAREN);
    bump(l, p);
    expression(l, p);
    trivia(l, p);
    if (at(l, ')'))
      bump(l, p);
    syn_append(into, p);
    return;
  }
  size_t n;
  enum syntax kind = peek(l, &n);
  if (kind == NAME || kind == NUMBER) {
    bump(l, into);
    return;
  }
  syn_append(into, syn_new(ERROR));
}
static void expression(struct lexer *l, struct syn *into) {
  struct syn *e = syn_new(EXPR);
  primary(l, e);
  for (;;) {
    trivia(l, e);
    if (!at(l, '+') && !at(l, '-') && !at(l, '*') && !at(l, '/'))
      break;
    bump(l, e);
    primary(l, e);
  }
  syn_append(into, e);
}
static struct syn *parse(const char *text) {
  struct lexer l = {text, 0};
  struct syn *file = syn_new(FILE_);
  for (;;) {
    trivia(&l, file);
    if (at(&l, '\0'))
      return file;
    struct syn *let = syn_new(LET);
    bump(&l, let);
    trivia(&l, let);
    if (at(&l, '=')) {
      bump(&l, let);
      expression(&l, let);
    }
    if (at(&l, ';'))
      bump(&l, let);
    syn_append(file, let);
  }
}
static void write_text(const struct syn *s, FILE *out) {
  if (s->text)
    fputs(s->text, out);
  for (const struct syn *c = s->first; c; c = c->next)
    write_text(c, out);
}
static void dump(const struct syn *s, int depth) {
  printf("%*s%s %zu", 2 * depth, "", names[s->kind], s->length);
  if (s->text && s->kind != SPACE)
    printf(" '%s'", s->text);
  printf("\n");
  for (const struct syn *c = s->first; c; c = c->next)
    if (c->kind != SPACE)
      dump(c, depth + 1);
}
static struct syn *token_at(struct syn *s, size_t offset) {
  while (s && !s->text) {
    struct syn *c = s->first;
    while (c && offset >= c->length) {
      offset -= c->length;
      c = c->next;
    }
    s = c;
  }
  return s;
}
static int rename_all(struct syn *s, const char *from, const char *to) {
  int n = 0;
  for (struct syn *c = s->first, *next; c; c = next) {
    next = c->next;
    if (c->kind == NAME && strcmp(c->text, from) == 0) {
      syn_replace(c, token(NAME, to, strlen(to)));
      n++;
    } else
      n += rename_all(c, from, to);
  }
  return n;
}
static bool unwrap(struct syn *s) {
  for (struct syn *c = s->first; c; c = c->next) {
    if (c->kind == PAREN && c->first && c->first->next &&
        c->first->next->kind == EXPR &&
        c->first->next->first == c->first->next->last) {
      struct syn *inner = syn_detach(c->first->next->first);
      syn_replace(c, inner);
      return true;
    }
    if (unwrap(c))
      return true;
  }
  return false;
}
int main(void) {
  const char *source = "a = 1 + (b);\nlong = (a * 2) - a ;\n b=(c+(7));";
  struct syn *file = parse(source);
  write_text(file, stdout);
  printf("\n%d\n", file->length == strlen(source));
  dump(file, 0);
  struct syn *t = token_at(file, 20);
  if (t)
    printf("at 20: %s in %s\n", t->text, names[t->parent->kind]);
  int renamed = rename_all(file, "a", "total");
  printf("%d renamed\n", renamed);
  while (unwrap(file)) {
  }
  write_text(file, stdout);
  printf("\n");
  struct syn *gone = syn_detach(file->last);
  printf("took a %s of %zu, %zu left\n", names[gone->kind], gone->length,
         file->length);
  syn_free(gone);
  write_text(file, stdout);
  printf("\n");
  syn_free(file);
  return 0;
}
