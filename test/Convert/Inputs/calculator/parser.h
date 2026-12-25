#ifndef PARSER_H
#define PARSER_H
#include "ast.h"
#include "lexer.h"
struct parser {
    struct lexer lx;
    char error[128];
};
struct node *parse(struct parser *p, const char *src);
#endif
