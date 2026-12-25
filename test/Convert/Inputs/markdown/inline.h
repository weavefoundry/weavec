#ifndef INLINE_H
#define INLINE_H

#include "doc.h"
#include "strbuf.h"

void escape_html(struct strbuf *out, const char *s, size_t n);
void render_inline(const struct doc *d, struct strbuf *out, const char *s, size_t n);

#endif
