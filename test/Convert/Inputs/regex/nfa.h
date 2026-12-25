#ifndef NFA_H
#define NFA_H

#include <stddef.h>

#include "ast.h"

enum opcode { OP_CHAR, OP_ANY, OP_CLASS, OP_BOL, OP_EOL, OP_JMP, OP_SPLIT, OP_SAVE, OP_MATCH };

struct inst {
  enum opcode op;
  int x; /* a character, a class, a slot or a target */
  int y; /* the other target */
};

struct program {
  struct inst *code;
  int length;
  int capacity;
  struct charset *sets;
  int nsets;
  int slots;
};

struct program *nfa_compile(const struct node *root, int groups);
void nfa_free(struct program *prog);

#endif
