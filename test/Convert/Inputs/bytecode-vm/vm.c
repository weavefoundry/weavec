#include "vm.h"
#include "compiler.h"
#include "memory.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static void reset_stack(VM *vm) { vm->stack_top = vm->stack; }

void vm_init(VM *vm) {
  reset_stack(vm);
  vm->chunk = NULL;
  vm->ip = NULL;
  vm->objects = NULL;
  table_init(&vm->strings);
  table_init(&vm->globals);
}

void vm_free(VM *vm) {
  table_free(&vm->strings);
  table_free(&vm->globals);
  ObjString *object = vm->objects;
  while (object != NULL) {
    ObjString *next = object->next;
    free(object->chars);
    free(object);
    object = next;
  }
  vm->objects = NULL;
}

static uint32_t hash_string(const char *key, size_t length) {
  uint32_t hash = 2166136261u;
  for (size_t i = 0; i < length; i++) {
    hash ^= (uint8_t)key[i];
    hash *= 16777619;
  }
  return hash;
}

static ObjString *allocate_string(VM *vm, char *chars, size_t length, uint32_t hash) {
  ObjString *string = xmalloc(sizeof *string);
  string->length = length;
  string->chars = chars;
  string->hash = hash;
  string->next = vm->objects;
  vm->objects = string;
  table_set(&vm->strings, string, nil_value());
  return string;
}

ObjString *copy_string(VM *vm, const char *chars, size_t length) {
  uint32_t hash = hash_string(chars, length);
  ObjString *interned = table_find_string(&vm->strings, chars, length, hash);
  if (interned != NULL)
    return interned;
  char *heap_chars = xmalloc(length + 1);
  memcpy(heap_chars, chars, length);
  heap_chars[length] = '\0';
  return allocate_string(vm, heap_chars, length, hash);
}

ObjString *take_string(VM *vm, char *chars, size_t length) {
  uint32_t hash = hash_string(chars, length);
  ObjString *interned = table_find_string(&vm->strings, chars, length, hash);
  if (interned != NULL) {
    free(chars);
    return interned;
  }
  return allocate_string(vm, chars, length, hash);
}

static void push(VM *vm, Value value) {
  *vm->stack_top = value;
  vm->stack_top++;
}

static Value pop(VM *vm) {
  vm->stack_top--;
  return *vm->stack_top;
}

static Value peek(const VM *vm, int distance) { return vm->stack_top[-1 - distance]; }

static void runtime_error(VM *vm, const char *format, ...) {
  va_list args;
  va_start(args, format);
  vprintf(format, args);
  va_end(args);
  size_t instruction = (size_t)(vm->ip - vm->chunk->code - 1);
  printf("\n[line %d] in script\n", vm->chunk->lines[instruction]);
  reset_stack(vm);
}

static bool is_falsey(Value value) {
  return value.type == VAL_NIL || (value.type == VAL_BOOL && !value.as.boolean);
}

static void concatenate(VM *vm) {
  ObjString *b = pop(vm).as.string;
  ObjString *a = pop(vm).as.string;
  size_t length = a->length + b->length;
  char *chars = xmalloc(length + 1);
  memcpy(chars, a->chars, a->length);
  memcpy(chars + a->length, b->chars, b->length);
  chars[length] = '\0';
  push(vm, string_value(take_string(vm, chars, length)));
}

static InterpretResult run(VM *vm) {
#define READ_BYTE() (*vm->ip++)
#define READ_SHORT() (vm->ip += 2, (uint16_t)((vm->ip[-2] << 8) | vm->ip[-1]))
#define READ_CONSTANT() (vm->chunk->constants.values[READ_BYTE()])
#define BINARY_OP(make, op)                                                                        \
  do {                                                                                             \
    if (peek(vm, 0).type != VAL_NUMBER || peek(vm, 1).type != VAL_NUMBER) {                        \
      runtime_error(vm, "Operands must be numbers.");                                              \
      return INTERPRET_RUNTIME_ERROR;                                                              \
    }                                                                                              \
    double b = pop(vm).as.number;                                                                  \
    double a = pop(vm).as.number;                                                                  \
    push(vm, make(a op b));                                                                        \
  } while (0)

  for (;;) {
    uint8_t instruction = READ_BYTE();
    switch (instruction) {
    case OP_CONSTANT: push(vm, READ_CONSTANT()); break;
    case OP_NIL: push(vm, nil_value()); break;
    case OP_TRUE: push(vm, bool_value(true)); break;
    case OP_FALSE: push(vm, bool_value(false)); break;
    case OP_POP: pop(vm); break;
    case OP_GET_GLOBAL: {
      ObjString *name = READ_CONSTANT().as.string;
      Value value;
      if (!table_get(&vm->globals, name, &value)) {
        runtime_error(vm, "Undefined variable '%s'.", name->chars);
        return INTERPRET_RUNTIME_ERROR;
      }
      push(vm, value);
      break;
    }
    case OP_DEFINE_GLOBAL: {
      ObjString *name = READ_CONSTANT().as.string;
      table_set(&vm->globals, name, peek(vm, 0));
      pop(vm);
      break;
    }
    case OP_SET_GLOBAL: {
      ObjString *name = READ_CONSTANT().as.string;
      if (table_set(&vm->globals, name, peek(vm, 0))) {
        table_delete(&vm->globals, name);
        runtime_error(vm, "Undefined variable '%s'.", name->chars);
        return INTERPRET_RUNTIME_ERROR;
      }
      break;
    }
    case OP_EQUAL: {
      Value b = pop(vm);
      Value a = pop(vm);
      push(vm, bool_value(values_equal(a, b)));
      break;
    }
    case OP_GREATER: BINARY_OP(bool_value, >); break;
    case OP_LESS: BINARY_OP(bool_value, <); break;
    case OP_ADD:
      if (peek(vm, 0).type == VAL_STRING && peek(vm, 1).type == VAL_STRING) {
        concatenate(vm);
        break;
      }
      BINARY_OP(number_value, +);
      break;
    case OP_SUBTRACT: BINARY_OP(number_value, -); break;
    case OP_MULTIPLY: BINARY_OP(number_value, *); break;
    case OP_DIVIDE: BINARY_OP(number_value, /); break;
    case OP_NOT: push(vm, bool_value(is_falsey(pop(vm)))); break;
    case OP_NEGATE:
      if (peek(vm, 0).type != VAL_NUMBER) {
        runtime_error(vm, "Operand must be a number.");
        return INTERPRET_RUNTIME_ERROR;
      }
      push(vm, number_value(-pop(vm).as.number));
      break;
    case OP_PRINT:
      print_value(pop(vm));
      printf("\n");
      break;
    case OP_JUMP: {
      uint16_t offset = READ_SHORT();
      vm->ip += offset;
      break;
    }
    case OP_JUMP_IF_FALSE: {
      uint16_t offset = READ_SHORT();
      if (is_falsey(peek(vm, 0)))
        vm->ip += offset;
      break;
    }
    case OP_LOOP: {
      uint16_t offset = READ_SHORT();
      vm->ip -= offset;
      break;
    }
    case OP_RETURN:
      return INTERPRET_OK;
    }
  }
}

InterpretResult interpret(VM *vm, const char *source) {
  Chunk chunk;
  chunk_init(&chunk);
  if (!compile(vm, source, &chunk)) {
    chunk_free(&chunk);
    return INTERPRET_COMPILE_ERROR;
  }
  vm->chunk = &chunk;
  vm->ip = chunk.code;
  InterpretResult result = run(vm);
  chunk_free(&chunk);
  vm->chunk = NULL;
  vm->ip = NULL;
  return result;
}
