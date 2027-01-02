#ifndef VM_H
#define VM_H
#include "chunk.h"
#include "table.h"

#define STACK_MAX 256

typedef struct {
  Chunk *chunk;
  uint8_t *ip;
  Value stack[STACK_MAX];
  Value *stack_top;
  Table strings;
  Table globals;
  ObjString *objects;
} VM;

typedef enum { INTERPRET_OK, INTERPRET_COMPILE_ERROR, INTERPRET_RUNTIME_ERROR } InterpretResult;

void vm_init(VM *vm);
void vm_free(VM *vm);
InterpretResult interpret(VM *vm, const char *source);
ObjString *copy_string(VM *vm, const char *chars, size_t length);
ObjString *take_string(VM *vm, char *chars, size_t length);
#endif
