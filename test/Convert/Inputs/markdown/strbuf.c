#include "strbuf.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void sb_init(struct strbuf *sb) {
  sb->data = NULL;
  sb->len = 0;
  sb->cap = 0;
}

void sb_free(struct strbuf *sb) {
  free(sb->data);
  sb_init(sb);
}

int sb_reserve(struct strbuf *sb, size_t extra) {
  size_t need = sb->len + extra + 1;
  if (need <= sb->cap)
    return 0;
  size_t cap = sb->cap ? sb->cap : 32;
  while (cap < need)
    cap *= 2;
  char *data = realloc(sb->data, cap);
  if (!data)
    return -1;
  sb->data = data;
  sb->cap = cap;
  return 0;
}

int sb_putc(struct strbuf *sb, char c) {
  if (sb_reserve(sb, 1) < 0)
    return -1;
  sb->data[sb->len++] = c;
  sb->data[sb->len] = '\0';
  return 0;
}

int sb_append(struct strbuf *sb, const char *s, size_t n) {
  if (sb_reserve(sb, n) < 0)
    return -1;
  memcpy(sb->data + sb->len, s, n);
  sb->len += n;
  sb->data[sb->len] = '\0';
  return 0;
}

int sb_puts(struct strbuf *sb, const char *s) {
  return sb_append(sb, s, strlen(s));
}

int sb_printf(struct strbuf *sb, const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  int n = vsnprintf(NULL, 0, fmt, ap);
  va_end(ap);
  if (n < 0 || sb_reserve(sb, (size_t)n) < 0)
    return -1;
  va_start(ap, fmt);
  vsnprintf(sb->data + sb->len, (size_t)n + 1, fmt, ap);
  va_end(ap);
  sb->len += (size_t)n;
  return 0;
}

char *sb_detach(struct strbuf *sb) {
  char *data = sb->data;
  if (!data)
    data = calloc(1, 1);
  sb_init(sb);
  return data;
}
