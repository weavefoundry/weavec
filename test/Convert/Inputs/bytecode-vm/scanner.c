#include "scanner.h"
#include <ctype.h>
#include <stdbool.h>
#include <string.h>

void scanner_init(Scanner *scanner, const char *source) {
  scanner->start = source;
  scanner->current = source;
  scanner->line = 1;
}

static bool match(Scanner *s, char expected) {
  if (*s->current == '\0' || *s->current != expected)
    return false;
  s->current++;
  return true;
}

static Token make_token(const Scanner *s, TokenType type) {
  Token token;
  token.type = type;
  token.start = s->start;
  token.length = (size_t)(s->current - s->start);
  token.line = s->line;
  return token;
}

static Token error_token(const Scanner *s, const char *message) {
  Token token;
  token.type = TOKEN_ERROR;
  token.start = message;
  token.length = strlen(message);
  token.line = s->line;
  return token;
}

static void skip_whitespace(Scanner *s) {
  for (;;) {
    char c = *s->current;
    if (c == ' ' || c == '\t' || c == '\r') {
      s->current++;
    } else if (c == '\n') {
      s->line++;
      s->current++;
    } else if (c == '/' && s->current[1] == '/') {
      while (*s->current != '\n' && *s->current != '\0')
        s->current++;
    } else {
      return;
    }
  }
}

static TokenType identifier_type(const Scanner *s) {
  static const struct {
    const char *name;
    TokenType type;
  } keywords[] = {
      {"else", TOKEN_ELSE}, {"false", TOKEN_FALSE}, {"if", TOKEN_IF},   {"nil", TOKEN_NIL},
      {"print", TOKEN_PRINT}, {"true", TOKEN_TRUE}, {"var", TOKEN_VAR}, {"while", TOKEN_WHILE},
  };
  size_t length = (size_t)(s->current - s->start);
  for (size_t i = 0; i < sizeof keywords / sizeof keywords[0]; i++)
    if (strlen(keywords[i].name) == length && memcmp(keywords[i].name, s->start, length) == 0)
      return keywords[i].type;
  return TOKEN_IDENTIFIER;
}

Token scan_token(Scanner *s) {
  skip_whitespace(s);
  s->start = s->current;
  if (*s->current == '\0')
    return make_token(s, TOKEN_EOF);
  char c = *s->current++;
  if (isalpha((unsigned char)c) || c == '_') {
    while (isalnum((unsigned char)*s->current) || *s->current == '_')
      s->current++;
    return make_token(s, identifier_type(s));
  }
  if (isdigit((unsigned char)c)) {
    while (isdigit((unsigned char)*s->current))
      s->current++;
    if (*s->current == '.' && isdigit((unsigned char)s->current[1])) {
      s->current++;
      while (isdigit((unsigned char)*s->current))
        s->current++;
    }
    return make_token(s, TOKEN_NUMBER);
  }
  switch (c) {
  case '(': return make_token(s, TOKEN_LEFT_PAREN);
  case ')': return make_token(s, TOKEN_RIGHT_PAREN);
  case '{': return make_token(s, TOKEN_LEFT_BRACE);
  case '}': return make_token(s, TOKEN_RIGHT_BRACE);
  case ';': return make_token(s, TOKEN_SEMICOLON);
  case '-': return make_token(s, TOKEN_MINUS);
  case '+': return make_token(s, TOKEN_PLUS);
  case '/': return make_token(s, TOKEN_SLASH);
  case '*': return make_token(s, TOKEN_STAR);
  case '!': return make_token(s, match(s, '=') ? TOKEN_BANG_EQUAL : TOKEN_BANG);
  case '=': return make_token(s, match(s, '=') ? TOKEN_EQUAL_EQUAL : TOKEN_EQUAL);
  case '<': return make_token(s, match(s, '=') ? TOKEN_LESS_EQUAL : TOKEN_LESS);
  case '>': return make_token(s, match(s, '=') ? TOKEN_GREATER_EQUAL : TOKEN_GREATER);
  case '"':
    while (*s->current != '"' && *s->current != '\0') {
      if (*s->current == '\n')
        s->line++;
      s->current++;
    }
    if (*s->current == '\0')
      return error_token(s, "Unterminated string.");
    s->current++;
    return make_token(s, TOKEN_STRING);
  }
  return error_token(s, "Unexpected character.");
}
