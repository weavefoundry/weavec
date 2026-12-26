#include "compiler.h"
#include "scanner.h"
#include <stdio.h>
#include <stdlib.h>

typedef struct {
  VM *vm;
  Chunk *chunk;
  Scanner scanner;
  Token current;
  Token previous;
  bool had_error;
  bool panic_mode;
} Parser;

typedef enum {
  PREC_NONE, PREC_ASSIGNMENT, PREC_EQUALITY, PREC_COMPARISON,
  PREC_TERM, PREC_FACTOR, PREC_UNARY, PREC_PRIMARY
} Precedence;

typedef void (*ParseFn)(Parser *parser, bool can_assign);

typedef struct {
  ParseFn prefix;
  ParseFn infix;
  Precedence precedence;
} ParseRule;

static const ParseRule *get_rule(TokenType type);
static void statement(Parser *p);

static void error_at(Parser *p, const Token *token, const char *message) {
  if (p->panic_mode)
    return;
  p->panic_mode = true;
  p->had_error = true;
  printf("[line %d] Error", token->line);
  if (token->type == TOKEN_EOF)
    printf(" at end");
  else if (token->type != TOKEN_ERROR)
    printf(" at '%.*s'", (int)token->length, token->start);
  printf(": %s\n", message);
}

static void advance(Parser *p) {
  p->previous = p->current;
  for (;;) {
    p->current = scan_token(&p->scanner);
    if (p->current.type != TOKEN_ERROR)
      break;
    error_at(p, &p->current, p->current.start);
  }
}

static void consume(Parser *p, TokenType type, const char *message) {
  if (p->current.type == type) {
    advance(p);
    return;
  }
  error_at(p, &p->current, message);
}

static bool check(const Parser *p, TokenType type) { return p->current.type == type; }

static bool match(Parser *p, TokenType type) {
  if (!check(p, type))
    return false;
  advance(p);
  return true;
}

static void emit(Parser *p, uint8_t byte) { chunk_write(p->chunk, byte, p->previous.line); }

static void emit2(Parser *p, uint8_t a, uint8_t b) {
  emit(p, a);
  emit(p, b);
}

static uint8_t make_constant(Parser *p, Value value) {
  int constant = chunk_add_constant(p->chunk, value);
  if (constant > UINT8_MAX) {
    error_at(p, &p->previous, "Too many constants in one chunk.");
    return 0;
  }
  return (uint8_t)constant;
}

static int emit_jump(Parser *p, uint8_t op) {
  emit(p, op);
  emit2(p, 0xff, 0xff);
  return p->chunk->count - 2;
}

static void patch_jump(Parser *p, int offset) {
  int jump = p->chunk->count - offset - 2;
  if (jump > UINT16_MAX)
    error_at(p, &p->previous, "Too much code to jump over.");
  p->chunk->code[offset] = (jump >> 8) & 0xff;
  p->chunk->code[offset + 1] = jump & 0xff;
}

static void emit_loop(Parser *p, int start) {
  emit(p, OP_LOOP);
  int offset = p->chunk->count - start + 2;
  if (offset > UINT16_MAX)
    error_at(p, &p->previous, "Loop body too large.");
  emit2(p, (offset >> 8) & 0xff, offset & 0xff);
}

static void parse_precedence(Parser *p, Precedence precedence) {
  advance(p);
  ParseFn prefix = get_rule(p->previous.type)->prefix;
  if (prefix == NULL) {
    error_at(p, &p->previous, "Expect expression.");
    return;
  }
  bool can_assign = precedence <= PREC_ASSIGNMENT;
  prefix(p, can_assign);
  while (precedence <= get_rule(p->current.type)->precedence) {
    advance(p);
    ParseFn infix = get_rule(p->previous.type)->infix;
    infix(p, can_assign);
  }
  if (can_assign && match(p, TOKEN_EQUAL))
    error_at(p, &p->previous, "Invalid assignment target.");
}

static void expression(Parser *p) { parse_precedence(p, PREC_ASSIGNMENT); }

static void binary(Parser *p, bool can_assign) {
  (void)can_assign;
  TokenType op = p->previous.type;
  parse_precedence(p, (Precedence)(get_rule(op)->precedence + 1));
  switch (op) {
  case TOKEN_BANG_EQUAL: emit2(p, OP_EQUAL, OP_NOT); break;
  case TOKEN_EQUAL_EQUAL: emit(p, OP_EQUAL); break;
  case TOKEN_GREATER: emit(p, OP_GREATER); break;
  case TOKEN_GREATER_EQUAL: emit2(p, OP_LESS, OP_NOT); break;
  case TOKEN_LESS: emit(p, OP_LESS); break;
  case TOKEN_LESS_EQUAL: emit2(p, OP_GREATER, OP_NOT); break;
  case TOKEN_PLUS: emit(p, OP_ADD); break;
  case TOKEN_MINUS: emit(p, OP_SUBTRACT); break;
  case TOKEN_STAR: emit(p, OP_MULTIPLY); break;
  case TOKEN_SLASH: emit(p, OP_DIVIDE); break;
  default: return;
  }
}

static void grouping(Parser *p, bool can_assign) {
  (void)can_assign;
  expression(p);
  consume(p, TOKEN_RIGHT_PAREN, "Expect ')' after expression.");
}

static void unary(Parser *p, bool can_assign) {
  (void)can_assign;
  TokenType op = p->previous.type;
  parse_precedence(p, PREC_UNARY);
  emit(p, op == TOKEN_MINUS ? OP_NEGATE : OP_NOT);
}

static void number(Parser *p, bool can_assign) {
  (void)can_assign;
  double value = strtod(p->previous.start, NULL);
  emit2(p, OP_CONSTANT, make_constant(p, number_value(value)));
}

static void string(Parser *p, bool can_assign) {
  (void)can_assign;
  ObjString *s = copy_string(p->vm, p->previous.start + 1, p->previous.length - 2);
  emit2(p, OP_CONSTANT, make_constant(p, string_value(s)));
}

static void literal(Parser *p, bool can_assign) {
  (void)can_assign;
  switch (p->previous.type) {
  case TOKEN_FALSE: emit(p, OP_FALSE); break;
  case TOKEN_NIL: emit(p, OP_NIL); break;
  case TOKEN_TRUE: emit(p, OP_TRUE); break;
  default: return;
  }
}

static uint8_t identifier_constant(Parser *p, const Token *name) {
  return make_constant(p, string_value(copy_string(p->vm, name->start, name->length)));
}

static void variable(Parser *p, bool can_assign) {
  uint8_t name = identifier_constant(p, &p->previous);
  if (can_assign && match(p, TOKEN_EQUAL)) {
    expression(p);
    emit2(p, OP_SET_GLOBAL, name);
  } else {
    emit2(p, OP_GET_GLOBAL, name);
  }
}

static const ParseRule rules[] = {
    [TOKEN_LEFT_PAREN] = {grouping, NULL, PREC_NONE},
    [TOKEN_MINUS] = {unary, binary, PREC_TERM},
    [TOKEN_PLUS] = {NULL, binary, PREC_TERM},
    [TOKEN_SLASH] = {NULL, binary, PREC_FACTOR},
    [TOKEN_STAR] = {NULL, binary, PREC_FACTOR},
    [TOKEN_BANG] = {unary, NULL, PREC_NONE},
    [TOKEN_BANG_EQUAL] = {NULL, binary, PREC_EQUALITY},
    [TOKEN_EQUAL_EQUAL] = {NULL, binary, PREC_EQUALITY},
    [TOKEN_GREATER] = {NULL, binary, PREC_COMPARISON},
    [TOKEN_GREATER_EQUAL] = {NULL, binary, PREC_COMPARISON},
    [TOKEN_LESS] = {NULL, binary, PREC_COMPARISON},
    [TOKEN_LESS_EQUAL] = {NULL, binary, PREC_COMPARISON},
    [TOKEN_IDENTIFIER] = {variable, NULL, PREC_NONE},
    [TOKEN_STRING] = {string, NULL, PREC_NONE},
    [TOKEN_NUMBER] = {number, NULL, PREC_NONE},
    [TOKEN_FALSE] = {literal, NULL, PREC_NONE},
    [TOKEN_NIL] = {literal, NULL, PREC_NONE},
    [TOKEN_TRUE] = {literal, NULL, PREC_NONE},
    [TOKEN_EOF] = {NULL, NULL, PREC_NONE},
};

static const ParseRule *get_rule(TokenType type) { return &rules[type]; }

static void synchronize(Parser *p) {
  p->panic_mode = false;
  while (p->current.type != TOKEN_EOF) {
    if (p->previous.type == TOKEN_SEMICOLON)
      return;
    switch (p->current.type) {
    case TOKEN_VAR:
    case TOKEN_IF:
    case TOKEN_WHILE:
    case TOKEN_PRINT:
      return;
    default:
      break;
    }
    advance(p);
  }
}

static void declaration(Parser *p) {
  if (match(p, TOKEN_VAR)) {
    consume(p, TOKEN_IDENTIFIER, "Expect variable name.");
    uint8_t name = identifier_constant(p, &p->previous);
    if (match(p, TOKEN_EQUAL))
      expression(p);
    else
      emit(p, OP_NIL);
    consume(p, TOKEN_SEMICOLON, "Expect ';' after variable declaration.");
    emit2(p, OP_DEFINE_GLOBAL, name);
  } else {
    statement(p);
  }
  if (p->panic_mode)
    synchronize(p);
}

static void statement(Parser *p) {
  if (match(p, TOKEN_PRINT)) {
    expression(p);
    consume(p, TOKEN_SEMICOLON, "Expect ';' after value.");
    emit(p, OP_PRINT);
  } else if (match(p, TOKEN_IF)) {
    consume(p, TOKEN_LEFT_PAREN, "Expect '(' after 'if'.");
    expression(p);
    consume(p, TOKEN_RIGHT_PAREN, "Expect ')' after condition.");
    int then_jump = emit_jump(p, OP_JUMP_IF_FALSE);
    emit(p, OP_POP);
    statement(p);
    int else_jump = emit_jump(p, OP_JUMP);
    patch_jump(p, then_jump);
    emit(p, OP_POP);
    if (match(p, TOKEN_ELSE))
      statement(p);
    patch_jump(p, else_jump);
  } else if (match(p, TOKEN_WHILE)) {
    int start = p->chunk->count;
    consume(p, TOKEN_LEFT_PAREN, "Expect '(' after 'while'.");
    expression(p);
    consume(p, TOKEN_RIGHT_PAREN, "Expect ')' after condition.");
    int exit_jump = emit_jump(p, OP_JUMP_IF_FALSE);
    emit(p, OP_POP);
    statement(p);
    emit_loop(p, start);
    patch_jump(p, exit_jump);
    emit(p, OP_POP);
  } else if (match(p, TOKEN_LEFT_BRACE)) {
    while (!check(p, TOKEN_RIGHT_BRACE) && !check(p, TOKEN_EOF))
      declaration(p);
    consume(p, TOKEN_RIGHT_BRACE, "Expect '}' after block.");
  } else {
    expression(p);
    consume(p, TOKEN_SEMICOLON, "Expect ';' after expression.");
    emit(p, OP_POP);
  }
}

bool compile(VM *vm, const char *source, Chunk *chunk) {
  Parser parser = {.vm = vm, .chunk = chunk};
  scanner_init(&parser.scanner, source);
  advance(&parser);
  while (!match(&parser, TOKEN_EOF))
    declaration(&parser);
  emit(&parser, OP_RETURN);
  return !parser.had_error;
}
