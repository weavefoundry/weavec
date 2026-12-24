// RFC 0043: a growing string buffer, written as a C programmer would,
// with no annotation but the owners and the counts; it runs clean.
// CLEAN
// FLAGS: -O2 -fweavec-safe
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct strbuf {
  char *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) data;
  size_t len, cap;
};

int sb_reserve(struct strbuf *b, size_t extra) {
  size_t need = b->len + extra + 1;
  if (need <= b->cap)
    return 0;
  size_t cap = b->cap ? b->cap : 16;
  while (cap < need)
    cap *= 2;
  char *data = realloc(b->data, cap);
  if (!data)
    return -1;
  b->data = data;
  b->cap = cap;
  return 0;
}

int sb_append(struct strbuf *b, const char *WEAVEC_COUNTED_BY(n) s, size_t n) {
  if (sb_reserve(b, n) != 0)
    return -1;
  memcpy(b->data + b->len, s, n);
  b->len += n;
  b->data[b->len] = '\0';
  return 0;
}

int sb_putc(struct strbuf *b, char c) { return sb_append(b, &c, 1); }

int sb_puts(struct strbuf *b, const char *WEAVEC_NULL_TERMINATED s) {
  size_t n = strlen(s);
  if (sb_reserve(b, n) != 0)
    return -1;
  memcpy(b->data + b->len, s, n + 1);
  b->len += n;
  return 0;
}

char *WEAVEC_OWNED sb_take(struct strbuf *b) {
  char *WEAVEC_OWNED out = b->data;
  b->data = NULL;
  b->len = b->cap = 0;
  return out;
}

void sb_free(struct strbuf *WEAVEC_DROPS b) {
  free(b->data);
  *b = (struct strbuf){0};
}

int main(void) {
  struct strbuf b = {0};
  if (sb_puts(&b, "hello") || sb_putc(&b, ' ') || sb_append(&b, "world!!", 5)) {
    sb_free(&b);
    return 1;
  }
  printf("%.*s %zu\n", (int)b.len, b.data, b.len);
  char *s = sb_take(&b);
  if (s)
    printf("%c\n", s[0]);
  free(s);
  sb_free(&b);
  return 0;
}
