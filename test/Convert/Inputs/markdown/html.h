#ifndef HTML_H
#define HTML_H

#include "doc.h"

/* The caller frees the text. */
char *html_render(const struct doc *d);

#endif
