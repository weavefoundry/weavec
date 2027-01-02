// A Markdown reader: a tree of nodes with a first and a last child, text
// buffers that become nodes, and links that are replaced by what is in them.
// RUN: %convert %s
#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum kind { DOC, PARA, HEADING, LIST, ITEM, CODE, TEXT, EMPH, STRONG, LINK };

struct node {
  enum kind kind;
  int level;
  char *text;
  char *url;
  struct node *first, *last;
  struct node *next;
};

static void *xalloc(size_t n) {
  void *p = calloc(1, n);
  if (!p)
    abort();
  return p;
}

static char *copy(const char *s, size_t n) {
  char *out = xalloc(n + 1);
  memcpy(out, s, n);
  out[n] = '\0';
  return out;
}

static struct node *node_new(enum kind kind) {
  struct node *n = xalloc(sizeof *n);
  n->kind = kind;
  return n;
}

static void append(struct node *parent, struct node *child) {
  if (parent->last)
    parent->last->next = child;
  else
    parent->first = child;
  parent->last = child;
}

static void node_free(struct node *n) {
  while (n) {
    struct node *next = n->next;
    node_free(n->first);
    free(n->text);
    free(n->url);
    free(n);
    n = next;
  }
}

struct buf {
  char *data;
  size_t len, cap;
};

static void put(struct buf *b, const char *s, size_t n) {
  if (b->len + n + 1 > b->cap) {
    size_t cap = b->cap ? b->cap * 2 : 64;
    while (cap < b->len + n + 1)
      cap *= 2;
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
static void puts_to(struct buf *b, const char *s) { put(b, s, strlen(s)); }

static void add_text(struct node *parent, struct buf *pending) {
  if (pending->len == 0)
    return;
  struct node *text = node_new(TEXT);
  text->text = pending->data;
  pending->data = NULL;
  pending->len = pending->cap = 0;
  append(parent, text);
}

static void inlines(struct node *parent, const char *s, size_t len) {
  struct buf pending = {0};
  size_t i = 0;
  while (i < len) {
    char c = s[i];
    if (c == '\\' && i + 1 < len) {
      put(&pending, &s[i + 1], 1);
      i += 2;
      continue;
    }
    if (c == '*') {
      bool strong = i + 1 < len && s[i + 1] == '*';
      size_t mark = strong ? 2 : 1;
      size_t end = i + mark;
      while (end + mark <= len && strncmp(&s[end], "**", mark) != 0)
        end++;
      if (end + mark <= len && end > i + mark) {
        add_text(parent, &pending);
        struct node *n = node_new(strong ? STRONG : EMPH);
        inlines(n, &s[i + mark], end - i - mark);
        append(parent, n);
        i = end + mark;
        continue;
      }
    }
    if (c == '[') {
      const char *close = memchr(&s[i], ']', len - i);
      if (close && close + 1 < s + len && close[1] == '(') {
        const char *stop = memchr(close, ')', (size_t)(s + len - close));
        if (stop) {
          add_text(parent, &pending);
          struct node *n = node_new(LINK);
          n->url = copy(close + 2, (size_t)(stop - close - 2));
          inlines(n, &s[i + 1], (size_t)(close - s) - i - 1);
          append(parent, n);
          i = (size_t)(stop - s) + 1;
          continue;
        }
      }
    }
    put(&pending, &c, 1);
    i++;
  }
  add_text(parent, &pending);
  free(pending.data);
}

struct reader {
  const char *at;
};

static char *read_line(struct reader *r) {
  if (*r->at == '\0')
    return NULL;
  const char *end = strchr(r->at, '\n');
  size_t len = end ? (size_t)(end - r->at) : strlen(r->at);
  char *line = copy(r->at, len);
  r->at += len + (end ? 1 : 0);
  return line;
}

static void flush(struct node *doc, struct buf *para) {
  if (para->len == 0)
    return;
  struct node *p = node_new(PARA);
  inlines(p, para->data, para->len);
  append(doc, p);
  para->len = 0;
}

static struct node *parse(const char *source) {
  struct node *doc = node_new(DOC);
  struct reader r = {source};
  struct buf para = {0};
  struct node *list = NULL;
  struct node *code = NULL;
  struct buf body = {0};
  char *line;
  while ((line = read_line(&r)) != NULL) {
    if (strncmp(line, "```", 3) == 0) {
      flush(doc, &para);
      if (code) {
        code->text = body.data ? body.data : copy("", 0);
        body = (struct buf){0};
        append(doc, code);
        code = NULL;
      } else {
        code = node_new(CODE);
        if (line[3])
          code->url = copy(line + 3, strlen(line + 3));
      }
      list = NULL;
      free(line);
      continue;
    }
    if (code) {
      puts_to(&body, line);
      puts_to(&body, "\n");
      free(line);
      continue;
    }
    size_t level = strspn(line, "#");
    if (level > 0 && level <= 6 && line[level] == ' ') {
      flush(doc, &para);
      list = NULL;
      struct node *h = node_new(HEADING);
      h->level = (int)level;
      inlines(h, line + level + 1, strlen(line + level + 1));
      append(doc, h);
    } else if (line[0] == '-' && line[1] == ' ') {
      flush(doc, &para);
      if (!list) {
        list = node_new(LIST);
        append(doc, list);
      }
      struct node *item = node_new(ITEM);
      inlines(item, line + 2, strlen(line + 2));
      append(list, item);
    } else if (line[0] == '\0') {
      flush(doc, &para);
      list = NULL;
    } else {
      if (para.len)
        puts_to(&para, " ");
      puts_to(&para, line);
      list = NULL;
    }
    free(line);
  }
  flush(doc, &para);
  if (code) {
    code->text = body.data;
    append(doc, code);
  } else {
    free(body.data);
  }
  free(para.data);
  return doc;
}

static void escape(struct buf *out, const char *s) {
  for (; *s; s++) {
    switch (*s) {
    case '<':
      puts_to(out, "&lt;");
      break;
    case '>':
      puts_to(out, "&gt;");
      break;
    case '&':
      puts_to(out, "&amp;");
      break;
    default:
      put(out, s, 1);
    }
  }
}

static void render(struct buf *out, const struct node *n);
static void children(struct buf *out, const struct node *n) {
  for (const struct node *c = n->first; c; c = c->next)
    render(out, c);
}
static void wrap(struct buf *out, const struct node *n, const char *tag) {
  puts_to(out, "<");
  puts_to(out, tag);
  puts_to(out, ">");
  children(out, n);
  puts_to(out, "</");
  puts_to(out, tag);
  puts_to(out, ">");
}

static void render(struct buf *out, const struct node *n) {
  static const char *const headings[] = {"h1", "h2", "h3", "h4", "h5", "h6"};
  switch (n->kind) {
  case DOC:
    for (const struct node *c = n->first; c; c = c->next) {
      render(out, c);
      puts_to(out, "\n");
    }
    break;
  case PARA:
    wrap(out, n, "p");
    break;
  case HEADING:
    wrap(out, n, headings[n->level - 1]);
    break;
  case LIST:
    wrap(out, n, "ul");
    break;
  case ITEM:
    wrap(out, n, "li");
    break;
  case EMPH:
    wrap(out, n, "em");
    break;
  case STRONG:
    wrap(out, n, "strong");
    break;
  case CODE:
    puts_to(out, "<pre>");
    if (n->text)
      escape(out, n->text);
    puts_to(out, "</pre>");
    break;
  case LINK:
    puts_to(out, "<a href=\"");
    escape(out, n->url);
    puts_to(out, "\">");
    children(out, n);
    puts_to(out, "</a>");
    break;
  case TEXT:
    escape(out, n->text);
    break;
  }
}

/* Replaces every link with its text, and returns how many there were. */
static int unlink_all(struct node *parent) {
  int count = 0;
  struct node *old = parent->first;
  parent->first = parent->last = NULL;
  while (old) {
    struct node *n = old;
    old = n->next;
    n->next = NULL;
    count += unlink_all(n);
    if (n->kind == LINK) {
      struct node *c = n->first;
      n->first = n->last = NULL;
      while (c) {
        struct node *next = c->next;
        c->next = NULL;
        append(parent, c);
        c = next;
      }
      node_free(n);
      count++;
    } else {
      append(parent, n);
    }
  }
  return count;
}

static size_t count(const struct node *n, enum kind kind) {
  size_t total = n->kind == kind;
  for (const struct node *c = n->first; c; c = c->next)
    total += count(c, kind);
  return total;
}

int main(void) {
  static const char source[] =
      "# A *small* document\n\nSome text with **bold and *nested* parts**,\n"
      "a [link](https://example.org/?a=1&b=2) and 1 < 2.\n\n- first\n"
      "- second [item](x)\n- \\*third\\*\n\n```c\nint a = b < c;\n```\n"
      "## End\nlast * line\n";
  struct node *doc = parse(source);
  struct buf out = {0};
  render(&out, doc);
  fputs(out.data, stdout);
  printf("%zu texts, %zu items\n", count(doc, TEXT), count(doc, ITEM));
  printf("%d links\n", unlink_all(doc));
  out.len = 0;
  render(&out, doc);
  fputs(out.data, stdout);
  free(out.data);
  node_free(doc);
  return 0;
}
