#include "nfa.h"

#include <stdlib.h>

static int emit(struct program *prog, enum opcode op, int x, int y) {
  if (prog->length == prog->capacity) {
    int capacity = prog->capacity ? prog->capacity * 2 : 16;
    struct inst *code = realloc(prog->code, (size_t)capacity * sizeof(*code));
    if (!code)
      return -1;
    prog->code = code;
    prog->capacity = capacity;
  }
  struct inst *i = &prog->code[prog->length];
  i->op = op;
  i->x = x;
  i->y = y;
  return prog->length++;
}

static int add_set(struct program *prog, const struct charset *set) {
  struct charset *sets = realloc(prog->sets, (size_t)(prog->nsets + 1) * sizeof(*sets));
  if (!sets)
    return -1;
  prog->sets = sets;
  sets[prog->nsets] = *set;
  return prog->nsets++;
}

static int compile(struct program *prog, const struct node *n);

static int compile_star(struct program *prog, const struct node *body) {
  int split = emit(prog, OP_SPLIT, 0, 0);
  if (split < 0 || compile(prog, body) < 0 || emit(prog, OP_JMP, split, 0) < 0)
    return -1;
  prog->code[split].x = split + 1;
  prog->code[split].y = prog->length;
  return 0;
}

static int compile_repeat(struct program *prog, const struct node *n) {
  for (int i = 0; i < n->u.repeat.min; i++)
    if (compile(prog, n->u.repeat.body) < 0)
      return -1;
  if (n->u.repeat.max < 0)
    return compile_star(prog, n->u.repeat.body);
  for (int i = n->u.repeat.min; i < n->u.repeat.max; i++) {
    int split = emit(prog, OP_SPLIT, 0, 0);
    if (split < 0 || compile(prog, n->u.repeat.body) < 0)
      return -1;
    prog->code[split].x = split + 1;
    prog->code[split].y = prog->length;
  }
  return 0;
}

static int compile_alternative(struct program *prog, const struct node *n) {
  int split = emit(prog, OP_SPLIT, 0, 0);
  if (split < 0 || compile(prog, n->u.pair.left) < 0)
    return -1;
  int jump = emit(prog, OP_JMP, 0, 0);
  if (jump < 0)
    return -1;
  prog->code[split].x = split + 1;
  prog->code[split].y = prog->length;
  if (compile(prog, n->u.pair.right) < 0)
    return -1;
  prog->code[jump].x = prog->length;
  return 0;
}

static int compile(struct program *prog, const struct node *n) {
  switch (n->type) {
  case NODE_EMPTY:
    return 0;
  case NODE_CHAR:
    return emit(prog, OP_CHAR, n->u.ch, 0);
  case NODE_ANY:
    return emit(prog, OP_ANY, 0, 0);
  case NODE_CLASS: {
    int set = add_set(prog, n->u.set);
    return set < 0 ? -1 : emit(prog, OP_CLASS, set, 0);
  }
  case NODE_BOL:
    return emit(prog, OP_BOL, 0, 0);
  case NODE_EOL:
    return emit(prog, OP_EOL, 0, 0);
  case NODE_CAT:
    if (compile(prog, n->u.pair.left) < 0)
      return -1;
    return compile(prog, n->u.pair.right);
  case NODE_ALT:
    return compile_alternative(prog, n);
  case NODE_REPEAT:
    return compile_repeat(prog, n);
  case NODE_GROUP:
    if (emit(prog, OP_SAVE, 2 * n->u.group.index, 0) < 0 || compile(prog, n->u.group.body) < 0)
      return -1;
    return emit(prog, OP_SAVE, 2 * n->u.group.index + 1, 0);
  }
  return -1;
}

struct program *nfa_compile(const struct node *root, int groups) {
  struct program *prog = calloc(1, sizeof(*prog));
  if (!prog)
    return NULL;
  prog->slots = 2 * (groups + 1);
  if (compile(prog, root) < 0 || emit(prog, OP_MATCH, 0, 0) < 0) {
    nfa_free(prog);
    return NULL;
  }
  return prog;
}

void nfa_free(struct program *prog) {
  if (!prog)
    return;
  free(prog->code);
  free(prog->sets);
  free(prog);
}
