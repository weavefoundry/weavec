// An editor's lines with undo and redo, which one function moves between two
// lists by pointers to their heads (RFC 0043, amendment 256).
// RUN: %convert %s
#include <ctype.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef struct line {
  char *text;
  size_t len, cap;
} line;
typedef struct buffer {
  line *lines;
  size_t count, cap;
  char *name;
  bool dirty;
} buffer;
typedef enum { OP_INSERT, OP_DELETE, OP_REPLACE } op_kind;
typedef struct change {
  op_kind kind;
  size_t at;
  char *before, *after;
  struct change *next;
} change;
typedef struct editor {
  buffer buf;
  change *undo, *redo;
  char *regs[26];
  size_t cursor;
  char message[80];
} editor;
static void *xmalloc(size_t n) {
  void *p = malloc(n);
  if (!p) {
    perror("malloc");
    exit(1);
  }
  return p;
}
static char *xstrdup(const char *s) {
  size_t n = strlen(s) + 1;
  char *p = xmalloc(n);
  memcpy(p, s, n);
  return p;
}
static void say(editor *e, const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(e->message, sizeof e->message, fmt, ap);
  va_end(ap);
}
static void line_set(line *l, const char *text) {
  size_t n = strlen(text);
  if (n + 1 > l->cap) {
    l->cap = (n + 1) * 2;
    char *p = realloc(l->text, l->cap);
    if (!p)
      exit(1);
    l->text = p;
  }
  memcpy(l->text, text, n + 1);
  l->len = n;
}
static void raw_insert(buffer *b, size_t at, const char *text) {
  if (b->count == b->cap) {
    size_t cap = b->cap ? b->cap * 2 : 8;
    line *p = realloc(b->lines, cap * sizeof *p);
    if (!p)
      exit(1);
    b->lines = p;
    b->cap = cap;
  }
  memmove(&b->lines[at + 1], &b->lines[at], (b->count - at) * sizeof *b->lines);
  memset(&b->lines[at], 0, sizeof b->lines[at]);
  b->count++;
  line_set(&b->lines[at], text);
  b->dirty = true;
}
static char *raw_delete(buffer *b, size_t at) {
  char *text = b->lines[at].text;
  memmove(&b->lines[at], &b->lines[at + 1],
          (b->count - at - 1) * sizeof *b->lines);
  b->count--;
  b->dirty = true;
  return text;
}
static void changes_free(change *c) {
  while (c) {
    change *next = c->next;
    free(c->before);
    free(c->after);
    free(c);
    c = next;
  }
}
static void record(editor *e, op_kind kind, size_t at, char *before,
                   char *after) {
  change *c = xmalloc(sizeof *c);
  *c = (change){kind, at, before, after, e->undo};
  e->undo = c;
  changes_free(e->redo);
  e->redo = NULL;
}
static void apply(editor *e, const change *c, bool forward) {
  switch (c->kind) {
  case OP_INSERT:
    if (forward)
      raw_insert(&e->buf, c->at, c->after);
    else
      free(raw_delete(&e->buf, c->at));
    break;
  case OP_DELETE:
    if (forward)
      free(raw_delete(&e->buf, c->at));
    else
      raw_insert(&e->buf, c->at, c->before);
    break;
  case OP_REPLACE:
    line_set(&e->buf.lines[c->at], forward ? c->after : c->before);
    break;
  }
  e->cursor = c->at < e->buf.count ? c->at
              : e->buf.count       ? e->buf.count - 1
                                   : 0;
}
static bool step(editor *e, bool undo) {
  change **from = undo ? &e->undo : &e->redo, **to = undo ? &e->redo : &e->undo;
  change *c = *from;
  if (!c) {
    say(e, "nothing to %s", undo ? "undo" : "redo");
    return false;
  }
  *from = c->next;
  apply(e, c, !undo);
  c->next = *to;
  *to = c;
  return true;
}
static void ed_insert(editor *e, size_t at, const char *text) {
  if (at > e->buf.count)
    at = e->buf.count;
  raw_insert(&e->buf, at, text);
  record(e, OP_INSERT, at, NULL, xstrdup(text));
  e->cursor = at;
}
static bool ed_delete(editor *e, size_t at, int reg) {
  if (at >= e->buf.count) {
    say(e, "no line %zu", at + 1);
    return false;
  }
  char *text = raw_delete(&e->buf, at);
  if (reg >= 0) {
    free(e->regs[reg]);
    e->regs[reg] = xstrdup(text);
  }
  record(e, OP_DELETE, at, text, NULL);
  return true;
}
static size_t ed_replace(editor *e, const char *from, const char *to) {
  size_t hits = 0, nf = strlen(from), nt = strlen(to);
  if (!nf)
    return 0;
  for (size_t i = 0; i < e->buf.count; i++) {
    const char *s = e->buf.lines[i].text;
    size_t n = 0;
    for (const char *p = strstr(s, from); p; p = strstr(p + nf, from))
      n++;
    if (!n)
      continue;
    char *out = xmalloc(e->buf.lines[i].len + n * nt + 1), *w = out;
    const char *p;
    while ((p = strstr(s, from)) != NULL) {
      memcpy(w, s, (size_t)(p - s));
      w += p - s;
      memcpy(w, to, nt);
      w += nt;
      s = p + nf;
    }
    strcpy(w, s);
    record(e, OP_REPLACE, i, xstrdup(e->buf.lines[i].text), out);
    line_set(&e->buf.lines[i], out);
    hits += n;
  }
  return hits;
}
static void show(const editor *e) {
  for (size_t i = 0; i < e->buf.count; i++)
    printf("%c%2zu %s\n", i == e->cursor ? '>' : ' ', i + 1,
           e->buf.lines[i].text);
  if (e->message[0])
    printf("-- %s\n", e->message);
}
static void ed_free(editor *e) {
  for (size_t i = 0; i < e->buf.count; i++)
    free(e->buf.lines[i].text);
  free(e->buf.lines);
  free(e->buf.name);
  changes_free(e->undo);
  changes_free(e->redo);
  for (int i = 0; i < 26; i++)
    free(e->regs[i]);
}
static bool command(editor *e, char *cmd) {
  e->message[0] = '\0';
  char *arg = cmd + 1;
  while (isspace((unsigned char)*arg))
    arg++;
  switch (cmd[0]) {
  case 'a':
    ed_insert(e, e->buf.count ? e->cursor + 1 : 0, arg);
    break;
  case 'i':
    ed_insert(e, e->cursor, arg);
    break;
  case 'd':
    ed_delete(e, e->cursor, *arg ? tolower((unsigned char)*arg) - 'a' : -1);
    if (e->cursor && e->cursor >= e->buf.count)
      e->cursor--;
    break;
  case 'p': {
    int r = tolower((unsigned char)*arg) - 'a';
    if (r < 0 || r > 25 || !e->regs[r])
      say(e, "empty register");
    else
      ed_insert(e, e->cursor + 1, e->regs[r]);
    break;
  }
  case 's': {
    char *to = strchr(arg, '/');
    if (!to) {
      say(e, "usage: s from/to");
      break;
    }
    *to++ = '\0';
    say(e, "%zu replaced", ed_replace(e, arg, to));
    break;
  }
  case 'g': {
    long n = strtol(arg, NULL, 10);
    if (n < 1 || (size_t)n > e->buf.count)
      say(e, "no line %ld", n);
    else
      e->cursor = (size_t)n - 1;
    break;
  }
  case '/': {
    size_t i;
    for (i = 0; i < e->buf.count; i++) {
      size_t at = (e->cursor + 1 + i) % e->buf.count;
      if (strstr(e->buf.lines[at].text, arg)) {
        e->cursor = at;
        break;
      }
    }
    if (i == e->buf.count)
      say(e, "not found: %s", arg);
    break;
  }
  case 'n':
    free(e->buf.name);
    e->buf.name = xstrdup(arg);
    say(e, "named %s", e->buf.name);
    break;
  case 'u':
    step(e, true);
    break;
  case 'r':
    step(e, false);
    break;
  case 'q':
    return false;
  default:
    say(e, "unknown command %c", cmd[0]);
  }
  return true;
}
int main(void) {
  editor e;
  memset(&e, 0, sizeof e);
  const char *script[] = {"n notes.txt",
                          "a hello world",
                          "a second line",
                          "a the third line, a line",
                          "i before the third",
                          "s line/row",
                          "u",
                          "u",
                          "r",
                          "r",
                          "g 1",
                          "d x",
                          "p x",
                          "p y",
                          "/ third",
                          "/ nowhere",
                          "s zz",
                          "u",
                          "u",
                          "u",
                          "u",
                          "u",
                          "u",
                          "u",
                          "u",
                          "u",
                          "a again",
                          "r",
                          "z",
                          "q",
                          "a never"};
  for (size_t i = 0; i < sizeof script / sizeof *script; i++) {
    char *cmd = xstrdup(script[i]);
    printf("$ %s\n", cmd);
    bool go = command(&e, cmd);
    free(cmd);
    if (!go)
      break;
    show(&e);
  }
  printf("%s %s\n", e.buf.name, e.buf.dirty ? "changed" : "clean");
  ed_free(&e);
  return 0;
}
