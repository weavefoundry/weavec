#ifndef PARSE_H
#define PARSE_H

#include "doc.h"

/* Null when memory runs out. */
struct doc *markdown_parse(const char *text);

#endif
