#include "parse.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#include "strbuf.h"

struct lines {
  char **v;
  size_t n;
  size_t cap;
};

struct parser {
  struct doc *doc;
  int failed;
};

static void lines_free(struct lines *l) {
  for (size_t i = 0; i < l->n; i++)
    free(l->v[i]);
  free(l->v);
  l->v = NULL;
  l->n = l->cap = 0;
}

static int lines_push(struct lines *l, const char *s, size_t len) {
  if (l->n == l->cap) {
    size_t cap = l->cap ? l->cap * 2 : 16;
    char **v = realloc(l->v, cap * sizeof(*v));
    if (!v)
      return -1;
    l->v = v;
    l->cap = cap;
  }
  char *copy = malloc(len + 1);
  if (!copy)
    return -1;
  memcpy(copy, s, len);
  copy[len] = '\0';
  l->v[l->n++] = copy;
  return 0;
}

static int split_lines(struct lines *l, const char *text) {
  const char *start = text;
  for (const char *p = text;; p++) {
    if (*p == '\n' || *p == '\0') {
      size_t len = (size_t)(p - start);
      if (len > 0 && start[len - 1] == '\r')
        len--;
      if ((*p || len > 0) && lines_push(l, start, len) < 0)
        return -1;
      if (!*p)
        return 0;
      start = p + 1;
    }
  }
}

static const char *skip_space(const char *s) {
  while (*s == ' ' || *s == '\t')
    s++;
  return s;
}

static int is_blank(const char *s) { return *skip_space(s) == '\0'; }

static int heading_level(const char *s) {
  int n = 0;
  while (s[n] == '#')
    n++;
  return n >= 1 && n <= 6 && (s[n] == ' ' || s[n] == '\0') ? n : 0;
}

static int is_rule(const char *s) {
  char mark = 0;
  int count = 0;
  for (s = skip_space(s); *s; s++) {
    if (*s == ' ')
      continue;
    if (*s != '-' && *s != '*' && *s != '_')
      return 0;
    if (mark && *s != mark)
      return 0;
    mark = *s;
    count++;
  }
  return count >= 3;
}

/* The width of a list marker, or 0; *ordered says which kind. */
static int list_marker(const char *s, int *ordered) {
  if ((s[0] == '-' || s[0] == '*' || s[0] == '+') && s[1] == ' ') {
    *ordered = 0;
    return 2;
  }
  int n = 0;
  while (isdigit((unsigned char)s[n]))
    n++;
  if (n > 0 && n < 10 && s[n] == '.' && s[n + 1] == ' ') {
    *ordered = 1;
    return n + 2;
  }
  return 0;
}

/* [label]: url "title" */
static int parse_reference(struct parser *ps, const char *line) {
  const char *s = skip_space(line);
  if (*s != '[')
    return 0;
  const char *end = strchr(s, ']');
  if (!end || end[1] != ':')
    return 0;
  char *label = strndup(s + 1, (size_t)(end - s - 1));
  char *rest = strdup(skip_space(end + 2));
  char *title = NULL;
  int ok = 0;
  if (!label || !rest) {
    ps->failed = 1;
    goto out;
  }
  char *space = strchr(rest, ' ');
  if (space) {
    *space++ = '\0';
    char *open = strchr(space, '"');
    char *close = strrchr(space, '"');
    if (open && close > open) {
      *close = '\0';
      title = open + 1;
    }
  }
  if (*rest) {
    ok = 1;
    if (doc_add_ref(ps->doc, label, rest, title) < 0)
      ps->failed = 1;
  }
out:
  free(label);
  free(rest);
  return ok;
}

static struct block *add_block(struct parser *ps, struct block *parent, enum block_type type) {
  struct block *b = block_new(type);
  if (!b) {
    ps->failed = 1;
    return NULL;
  }
  block_append(parent, b);
  return b;
}

static void parse_blocks(struct parser *ps, struct block *parent, const struct lines *in);

static size_t parse_fence(struct parser *ps, struct block *parent, const struct lines *in,
                          size_t i) {
  struct strbuf sb;
  struct block *b = add_block(ps, parent, BLOCK_CODE);
  if (!b)
    return in->n;
  const char *info = skip_space(in->v[i] + 3);
  if (*info) {
    b->info = strdup(info);
    if (!b->info)
      ps->failed = 1;
  }
  sb_init(&sb);
  for (i++; i < in->n && strncmp(in->v[i], "```", 3) != 0; i++)
    if (sb_puts(&sb, in->v[i]) < 0 || sb_putc(&sb, '\n') < 0)
      ps->failed = 1;
  b->text = sb_detach(&sb);
  return i + 1;
}

static size_t parse_quote(struct parser *ps, struct block *parent, const struct lines *in,
                          size_t i) {
  struct lines inner = {0};
  struct block *b = add_block(ps, parent, BLOCK_QUOTE);
  if (!b)
    return in->n;
  for (; i < in->n && in->v[i][0] == '>'; i++) {
    const char *s = in->v[i] + 1;
    if (*s == ' ')
      s++;
    if (lines_push(&inner, s, strlen(s)) < 0)
      ps->failed = 1;
  }
  parse_blocks(ps, b, &inner);
  lines_free(&inner);
  return i;
}

static size_t parse_list(struct parser *ps, struct block *parent, const struct lines *in,
                         size_t i) {
  int ordered = 0;
  list_marker(in->v[i], &ordered);
  struct block *list = add_block(ps, parent, BLOCK_LIST);
  if (!list)
    return in->n;
  list->ordered = ordered;
  while (i < in->n) {
    int kind = 0;
    int width = list_marker(in->v[i], &kind);
    if (!width || kind != ordered)
      break;
    struct lines inner = {0};
    const char *first = in->v[i] + width;
    if (lines_push(&inner, first, strlen(first)) < 0)
      ps->failed = 1;
    for (i++; i < in->n; i++) {
      const char *s = in->v[i];
      if (strncmp(s, "  ", 2) == 0) {
        int skip = 0;
        while (skip < width && s[skip] == ' ')
          skip++;
        s += skip;
      } else {
        break;
      }
      if (lines_push(&inner, s, strlen(s)) < 0)
        ps->failed = 1;
    }
    struct block *item = add_block(ps, list, BLOCK_ITEM);
    if (item)
      parse_blocks(ps, item, &inner);
    lines_free(&inner);
  }
  return i;
}

static int starts_block(const char *s) {
  int ordered;
  return is_blank(s) || heading_level(s) || is_rule(s) || *s == '>' ||
         strncmp(s, "```", 3) == 0 || list_marker(s, &ordered);
}

static size_t parse_paragraph(struct parser *ps, struct block *parent, const struct lines *in,
                              size_t i) {
  struct strbuf sb;
  sb_init(&sb);
  size_t start = i;
  for (; i < in->n; i++) {
    if (i > start && starts_block(in->v[i]))
      break;
    if (i > start)
      sb_putc(&sb, '\n');
    sb_puts(&sb, skip_space(in->v[i]));
  }
  struct block *b = add_block(ps, parent, BLOCK_PARAGRAPH);
  if (!b) {
    sb_free(&sb);
    return in->n;
  }
  b->text = sb_detach(&sb);
  return i;
}

static void parse_blocks(struct parser *ps, struct block *parent, const struct lines *in) {
  size_t i = 0;
  while (i < in->n && !ps->failed) {
    const char *line = in->v[i];
    int level, ordered;
    if (is_blank(line)) {
      i++;
    } else if ((level = heading_level(line)) != 0) {
      struct block *b = add_block(ps, parent, BLOCK_HEADING);
      if (!b)
        return;
      b->level = level;
      const char *s = skip_space(line + level);
      size_t len = strlen(s);
      while (len > 0 && (s[len - 1] == '#' || s[len - 1] == ' '))
        len--;
      b->text = strndup(s, len);
      i++;
    } else if (is_rule(line)) {
      add_block(ps, parent, BLOCK_RULE);
      i++;
    } else if (strncmp(line, "```", 3) == 0) {
      i = parse_fence(ps, parent, in, i);
    } else if (*line == '>') {
      i = parse_quote(ps, parent, in, i);
    } else if (list_marker(line, &ordered)) {
      i = parse_list(ps, parent, in, i);
    } else if (parse_reference(ps, line)) {
      i++;
    } else {
      i = parse_paragraph(ps, parent, in, i);
    }
  }
}

struct doc *markdown_parse(const char *text) {
  struct parser ps = {0};
  struct lines lines = {0};
  ps.doc = doc_new();
  if (!ps.doc)
    return NULL;
  if (split_lines(&lines, text) < 0)
    goto fail;
  parse_blocks(&ps, ps.doc->root, &lines);
  if (ps.failed)
    goto fail;
  lines_free(&lines);
  return ps.doc;

fail:
  lines_free(&lines);
  doc_free(ps.doc);
  return NULL;
}
