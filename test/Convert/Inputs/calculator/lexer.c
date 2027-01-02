#include "lexer.h"
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

static const char *const names[] = {
    [TOK_END] = "end", [TOK_NUM] = "number", [TOK_NAME] = "name", [TOK_OP] = "operator",
    [TOK_LPAREN] = "(", [TOK_RPAREN] = ")", [TOK_COMMA] = ",", [TOK_BAD] = "bad",
};

const char *token_name(enum token_kind kind)
{
    return names[kind];
}

void lexer_init(struct lexer *lx, const char *src)
{
    memset(lx, 0, sizeof *lx);
    lx->src = lx->cur = src;
    lx->line = 1;
    lexer_next(lx);
}

static void emit(struct lexer *lx, enum token_kind kind, const char *start, const char *end)
{
    lx->tok.kind = kind;
    lx->tok.start = start;
    lx->tok.length = (size_t)(end - start);
    lx->tok.line = lx->line;
    lx->cur = end;
}

void lexer_next(struct lexer *lx)
{
    const char *p = lx->cur;
    while (isspace((unsigned char)*p) || *p == '#') {
        if (*p == '#') {
            while (*p && *p != '\n')
                p++;
            continue;
        }
        if (*p == '\n')
            lx->line++;
        p++;
    }
    const char *start = p;
    if (!*p) {
        emit(lx, TOK_END, start, p);
    } else if (isdigit((unsigned char)*p) || (*p == '.' && isdigit((unsigned char)p[1]))) {
        char *end;
        lx->tok.number = strtod(p, &end);
        emit(lx, TOK_NUM, start, end);
    } else if (isalpha((unsigned char)*p) || *p == '_') {
        while (isalnum((unsigned char)*p) || *p == '_')
            p++;
        emit(lx, TOK_NAME, start, p);
    } else if (*p == '(' || *p == ')' || *p == ',') {
        emit(lx, *p == '(' ? TOK_LPAREN : *p == ')' ? TOK_RPAREN : TOK_COMMA, start, p + 1);
    } else if (strchr("+-*/^=<>!", *p)) {
        p++;
        if (*p == '=' && strchr("=<>!", p[-1]))
            p++;
        emit(lx, TOK_OP, start, p);
    } else {
        emit(lx, TOK_BAD, start, p + 1);
    }
}
