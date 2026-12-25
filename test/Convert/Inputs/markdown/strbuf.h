#ifndef STRBUF_H
#define STRBUF_H

#include <stdarg.h>
#include <stddef.h>

struct strbuf {
  char *data;
  size_t len;
  size_t cap;
};

void sb_init(struct strbuf *sb);
void sb_free(struct strbuf *sb);
int sb_reserve(struct strbuf *sb, size_t extra);
int sb_putc(struct strbuf *sb, char c);
int sb_puts(struct strbuf *sb, const char *s);
int sb_append(struct strbuf *sb, const char *s, size_t n);
int sb_printf(struct strbuf *sb, const char *fmt, ...);
/* Hands the text to the caller, who frees it. */
char *sb_detach(struct strbuf *sb);

#endif
