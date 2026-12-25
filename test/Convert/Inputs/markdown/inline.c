#include "inline.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

typedef size_t (*inline_fn)(const struct doc *d, struct strbuf *out, const char *s, size_t n);

struct inline_rule {
  char mark;
  inline_fn render;
};

void escape_html(struct strbuf *out, const char *s, size_t n) {
  for (size_t i = 0; i < n; i++) {
    switch (s[i]) {
    case '&':
      sb_puts(out, "&amp;");
      break;
    case '<':
      sb_puts(out, "&lt;");
      break;
    case '>':
      sb_puts(out, "&gt;");
      break;
    case '"':
      sb_puts(out, "&quot;");
      break;
    default:
      sb_putc(out, s[i]);
    }
  }
}

static const char *find(const char *s, size_t n, const char *what) {
  size_t len = strlen(what);
  for (size_t i = 0; i + len <= n; i++)
    if (memcmp(s + i, what, len) == 0)
      return s + i;
  return NULL;
}

/* Each returns how much it took, or 0 if the text is not its own. */
static size_t render_code(const struct doc *d, struct strbuf *out, const char *s, size_t n) {
  (void)d;
  const char *end = memchr(s + 1, '`', n - 1);
  if (!end)
    return 0;
  sb_puts(out, "<code>");
  escape_html(out, s + 1, (size_t)(end - s) - 1);
  sb_puts(out, "</code>");
  return (size_t)(end - s) + 1;
}

static size_t render_emphasis(const struct doc *d, struct strbuf *out, const char *s, size_t n) {
  char mark[3] = {s[0], 0, 0};
  const char *tag = "em";
  size_t width = 1;
  if (n > 2 && s[1] == s[0]) {
    mark[1] = s[0];
    tag = "strong";
    width = 2;
  }
  if (n <= width || isspace((unsigned char)s[width]))
    return 0;
  const char *end = find(s + width, n - width, mark);
  if (!end || end == s + width)
    return 0;
  sb_printf(out, "<%s>", tag);
  render_inline(d, out, s + width, (size_t)(end - s) - width);
  sb_printf(out, "</%s>", tag);
  return (size_t)(end - s) + width;
}

static void open_link(struct strbuf *out, const char *url, size_t len, const char *title) {
  sb_puts(out, "<a href=\"");
  escape_html(out, url, len);
  if (title) {
    sb_puts(out, "\" title=\"");
    escape_html(out, title, strlen(title));
  }
  sb_puts(out, "\">");
}

static size_t render_link(const struct doc *d, struct strbuf *out, const char *s, size_t n) {
  const char *close = memchr(s, ']', n);
  if (!close)
    return 0;
  size_t text = (size_t)(close - s) - 1;
  size_t used = text + 2;
  if (used < n && s[used] == '(') {
    const char *end = memchr(s + used, ')', n - used);
    if (!end)
      return 0;
    open_link(out, s + used + 1, (size_t)(end - (s + used)) - 1, NULL);
    used = (size_t)(end - s) + 1;
  } else {
    size_t at = 1, len = text;
    if (used < n && s[used] == '[') {
      const char *end = memchr(s + used, ']', n - used);
      if (!end)
        return 0;
      at = used + 1;
      len = (size_t)(end - s) - at;
      used = (size_t)(end - s) + 1;
    }
    char *label = strndup(s + at, len);
    if (!label)
      return 0;
    const struct link_ref *ref = doc_find_ref(d, label);
    free(label);
    if (!ref)
      return 0;
    open_link(out, ref->url, strlen(ref->url), ref->title);
  }
  render_inline(d, out, s + 1, text);
  sb_puts(out, "</a>");
  return used;
}

static size_t render_escape(const struct doc *d, struct strbuf *out, const char *s, size_t n) {
  (void)d;
  if (n < 2 || !ispunct((unsigned char)s[1]))
    return 0;
  escape_html(out, s + 1, 1);
  return 2;
}

static const struct inline_rule rules[] = {
    {'`', render_code}, {'*', render_emphasis}, {'_', render_emphasis},
    {'[', render_link}, {'\\', render_escape},
};

void render_inline(const struct doc *d, struct strbuf *out, const char *s, size_t n) {
  size_t i = 0;
  while (i < n) {
    size_t used = 0;
    for (size_t r = 0; r < sizeof(rules) / sizeof(rules[0]); r++)
      if (rules[r].mark == s[i]) {
        used = rules[r].render(d, out, s + i, n - i);
        break;
      }
    if (used == 0) {
      escape_html(out, s + i, 1);
      used = 1;
    }
    i += used;
  }
}
