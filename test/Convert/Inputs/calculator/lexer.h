#ifndef LEXER_H
#define LEXER_H
#include <stddef.h>
enum token_kind { TOK_END, TOK_NUM, TOK_NAME, TOK_OP, TOK_LPAREN, TOK_RPAREN, TOK_COMMA, TOK_BAD };
struct token {
    enum token_kind kind;
    const char *start;
    size_t length;
    double number;
    int line;
};
struct lexer {
    const char *src;
    const char *cur;
    int line;
    struct token tok;
};
void lexer_init(struct lexer *lx, const char *src);
void lexer_next(struct lexer *lx);
const char *token_name(enum token_kind kind);
#endif
