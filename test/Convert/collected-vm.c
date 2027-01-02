// A virtual machine with a mark-and-sweep collector: objects that begin with a
// header, values with a tag, interned strings, and one function that allocates,
// resizes and releases (RFC 0043, amendments 174 to 178; RFC 0054, amendment
// 40; RFC 0061, amendment 40).
// RUN: %convert %s
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- values and objects ---- */
typedef struct Obj Obj;
typedef struct ObjString ObjString;
typedef enum { VAL_BOOL, VAL_NIL, VAL_NUMBER, VAL_OBJ } ValueType;
typedef struct {
  ValueType type;
  union {
    bool boolean;
    double number;
    Obj *obj;
  } as;
} Value;

#define IS_OBJ(value) ((value).type == VAL_OBJ)
#define IS_NUMBER(value) ((value).type == VAL_NUMBER)
#define AS_OBJ(value) ((value).as.obj)
#define AS_BOOL(value) ((value).as.boolean)
#define AS_NUMBER(value) ((value).as.number)
#define NIL_VAL ((Value){VAL_NIL, {.number = 0}})
#define BOOL_VAL(value) ((Value){VAL_BOOL, {.boolean = value}})
#define NUMBER_VAL(value) ((Value){VAL_NUMBER, {.number = value}})
#define OBJ_VAL(object) ((Value){VAL_OBJ, {.obj = (Obj *)object}})

typedef struct {
  int capacity;
  int count;
  Value *values;
} ValueArray;
typedef struct {
  int count;
  int capacity;
  uint8_t *code;
  int *lines;
  ValueArray constants;
} Chunk;
typedef enum { OBJ_FUNCTION, OBJ_STRING, OBJ_LIST } ObjType;
struct Obj {
  ObjType type;
  bool isMarked;
  struct Obj *next;
};
typedef struct {
  Obj obj;
  int arity;
  Chunk chunk;
  ObjString *name;
} ObjFunction;
struct ObjString {
  Obj obj;
  int length;
  char *chars;
  uint32_t hash;
};
typedef struct {
  Obj obj;
  ValueArray items;
} ObjList;
typedef struct {
  ObjString *key;
  Value value;
} Entry;
typedef struct {
  int count;
  int capacity;
  Entry *entries;
} Table;

#define OBJ_TYPE(value) (AS_OBJ(value)->type)
#define IS_STRING(value) isObjType(value, OBJ_STRING)
#define IS_LIST(value) isObjType(value, OBJ_LIST)
#define AS_STRING(value) ((ObjString *)AS_OBJ(value))
#define AS_CSTRING(value) (((ObjString *)AS_OBJ(value))->chars)
#define AS_LIST(value) ((ObjList *)AS_OBJ(value))
static inline bool isObjType(Value value, ObjType type) {
  return IS_OBJ(value) && AS_OBJ(value)->type == type;
}

/* ---- the machine ---- */
#define STACK_MAX 256
typedef struct {
  Chunk *chunk;
  uint8_t *ip;
  Value stack[STACK_MAX];
  Value *stackTop;
  Table globals;
  Table strings;
  size_t bytesAllocated;
  size_t nextGC;
  Obj *objects;
  int grayCount;
  int grayCapacity;
  Obj **grayStack;
} VM;
static VM vm;

static void push(Value value) {
  if (vm.stackTop == vm.stack + STACK_MAX) {
    fprintf(stderr, "stack overflow\n");
    exit(70);
  }
  *vm.stackTop = value;
  vm.stackTop++;
}
static Value pop(void) {
  vm.stackTop--;
  return *vm.stackTop;
}
static Value peek(int distance) { return vm.stackTop[-1 - distance]; }

/* ---- memory ---- */
#define GC_HEAP_GROW_FACTOR 2
#define ALLOCATE(type, count) (type *)reallocate(NULL, 0, sizeof(type) * (count))
#define FREE(type, pointer) reallocate(pointer, sizeof(type), 0)
#define GROW_CAPACITY(capacity) ((capacity) < 8 ? 8 : (capacity) * 2)
#define GROW_ARRAY(type, pointer, oldCount, newCount)                          \
  (type *)reallocate(pointer, sizeof(type) * (oldCount), sizeof(type) * (newCount))
#define FREE_ARRAY(type, pointer, oldCount)                                    \
  reallocate(pointer, sizeof(type) * (oldCount), 0)

static void collectGarbage(void);

static void *reallocate(void *pointer, size_t oldSize, size_t newSize) {
  vm.bytesAllocated += newSize - oldSize;
  if (newSize > oldSize && vm.bytesAllocated > vm.nextGC)
    collectGarbage();
  if (newSize == 0) {
    free(pointer);
    return NULL;
  }
  void *result = realloc(pointer, newSize);
  if (result == NULL)
    exit(1);
  return result;
}

static void initValueArray(ValueArray *array) {
  array->values = NULL;
  array->capacity = 0;
  array->count = 0;
}
static void writeValueArray(ValueArray *array, Value value) {
  if (array->capacity < array->count + 1) {
    int oldCapacity = array->capacity;
    array->capacity = GROW_CAPACITY(oldCapacity);
    array->values = GROW_ARRAY(Value, array->values, oldCapacity, array->capacity);
  }
  array->values[array->count] = value;
  array->count++;
}
static void freeValueArray(ValueArray *array) {
  FREE_ARRAY(Value, array->values, array->capacity);
  initValueArray(array);
}
static void initChunk(Chunk *chunk) {
  chunk->count = 0;
  chunk->capacity = 0;
  chunk->code = NULL;
  chunk->lines = NULL;
  initValueArray(&chunk->constants);
}
static void freeChunk(Chunk *chunk) {
  FREE_ARRAY(uint8_t, chunk->code, chunk->capacity);
  FREE_ARRAY(int, chunk->lines, chunk->capacity);
  freeValueArray(&chunk->constants);
  initChunk(chunk);
}
static void writeChunk(Chunk *chunk, uint8_t byte, int line) {
  if (chunk->capacity < chunk->count + 1) {
    int oldCapacity = chunk->capacity;
    chunk->capacity = GROW_CAPACITY(oldCapacity);
    chunk->code = GROW_ARRAY(uint8_t, chunk->code, oldCapacity, chunk->capacity);
    chunk->lines = GROW_ARRAY(int, chunk->lines, oldCapacity, chunk->capacity);
  }
  chunk->code[chunk->count] = byte;
  chunk->lines[chunk->count] = line;
  chunk->count++;
}
static int addConstant(Chunk *chunk, Value value) {
  push(value);
  writeValueArray(&chunk->constants, value);
  pop();
  return chunk->constants.count - 1;
}

/* ---- tables ---- */
#define TABLE_MAX_LOAD 0.75
static void initTable(Table *table) {
  table->count = 0;
  table->capacity = 0;
  table->entries = NULL;
}
static void freeTable(Table *table) {
  FREE_ARRAY(Entry, table->entries, table->capacity);
  initTable(table);
}
static Entry *findEntry(Entry *entries, int capacity, ObjString *key) {
  uint32_t index = key->hash & (uint32_t)(capacity - 1);
  Entry *tombstone = NULL;
  for (;;) {
    Entry *entry = &entries[index];
    if (entry->key == NULL) {
      if (entry->value.type == VAL_NIL)
        return tombstone != NULL ? tombstone : entry;
      else if (tombstone == NULL)
        tombstone = entry;
    } else if (entry->key == key) {
      return entry;
    }
    index = (index + 1) & (uint32_t)(capacity - 1);
  }
}
static void adjustCapacity(Table *table, int capacity) {
  Entry *entries = ALLOCATE(Entry, capacity);
  for (int i = 0; i < capacity; i++) {
    entries[i].key = NULL;
    entries[i].value = NIL_VAL;
  }
  table->count = 0;
  for (int i = 0; i < table->capacity; i++) {
    Entry *entry = &table->entries[i];
    if (entry->key == NULL)
      continue;
    Entry *dest = findEntry(entries, capacity, entry->key);
    dest->key = entry->key;
    dest->value = entry->value;
    table->count++;
  }
  FREE_ARRAY(Entry, table->entries, table->capacity);
  table->entries = entries;
  table->capacity = capacity;
}
static bool tableGet(Table *table, ObjString *key, Value *value) {
  if (table->count == 0)
    return false;
  Entry *entry = findEntry(table->entries, table->capacity, key);
  if (entry->key == NULL)
    return false;
  *value = entry->value;
  return true;
}
static bool tableSet(Table *table, ObjString *key, Value value) {
  if (table->count + 1 > table->capacity * TABLE_MAX_LOAD) {
    int capacity = GROW_CAPACITY(table->capacity);
    adjustCapacity(table, capacity);
  }
  Entry *entry = findEntry(table->entries, table->capacity, key);
  bool isNewKey = entry->key == NULL;
  if (isNewKey && entry->value.type == VAL_NIL)
    table->count++;
  entry->key = key;
  entry->value = value;
  return isNewKey;
}
static bool tableDelete(Table *table, ObjString *key) {
  if (table->count == 0)
    return false;
  Entry *entry = findEntry(table->entries, table->capacity, key);
  if (entry->key == NULL)
    return false;
  entry->key = NULL;
  entry->value = BOOL_VAL(true);
  return true;
}
static ObjString *tableFindString(Table *table, const char *chars, int length,
                                  uint32_t hash) {
  if (table->count == 0)
    return NULL;
  uint32_t index = hash & (uint32_t)(table->capacity - 1);
  for (;;) {
    Entry *entry = &table->entries[index];
    if (entry->key == NULL) {
      if (entry->value.type == VAL_NIL)
        return NULL;
    } else if (entry->key->length == length && entry->key->hash == hash &&
               memcmp(entry->key->chars, chars, (size_t)length) == 0) {
      return entry->key;
    }
    index = (index + 1) & (uint32_t)(table->capacity - 1);
  }
}

/* ---- objects ---- */
#define ALLOCATE_OBJ(type, objectType) (type *)allocateObject(sizeof(type), objectType)
static Obj *allocateObject(size_t size, ObjType type) {
  Obj *object = (Obj *)reallocate(NULL, 0, size);
  object->type = type;
  object->isMarked = false;
  object->next = vm.objects;
  vm.objects = object;
  return object;
}
static ObjFunction *newFunction(void) {
  ObjFunction *function = ALLOCATE_OBJ(ObjFunction, OBJ_FUNCTION);
  function->arity = 0;
  function->name = NULL;
  initChunk(&function->chunk);
  return function;
}
static ObjList *newList(void) {
  ObjList *list = ALLOCATE_OBJ(ObjList, OBJ_LIST);
  initValueArray(&list->items);
  return list;
}
static ObjString *allocateString(char *chars, int length, uint32_t hash) {
  ObjString *string = ALLOCATE_OBJ(ObjString, OBJ_STRING);
  string->length = length;
  string->chars = chars;
  string->hash = hash;
  push(OBJ_VAL(string));
  tableSet(&vm.strings, string, NIL_VAL);
  pop();
  return string;
}
static uint32_t hashString(const char *key, int length) {
  uint32_t hash = 2166136261u;
  for (int i = 0; i < length; i++) {
    hash ^= (uint8_t)key[i];
    hash *= 16777619;
  }
  return hash;
}
static ObjString *takeString(char *chars, int length) {
  uint32_t hash = hashString(chars, length);
  ObjString *interned = tableFindString(&vm.strings, chars, length, hash);
  if (interned != NULL) {
    FREE_ARRAY(char, chars, length + 1);
    return interned;
  }
  return allocateString(chars, length, hash);
}
static ObjString *copyString(const char *chars, int length) {
  uint32_t hash = hashString(chars, length);
  ObjString *interned = tableFindString(&vm.strings, chars, length, hash);
  if (interned != NULL)
    return interned;
  char *heapChars = ALLOCATE(char, length + 1);
  memcpy(heapChars, chars, (size_t)length);
  heapChars[length] = '\0';
  return allocateString(heapChars, length, hash);
}

/* ---- the collector ---- */
static void markObject(Obj *object) {
  if (object == NULL || object->isMarked)
    return;
  object->isMarked = true;
  if (vm.grayCapacity < vm.grayCount + 1) {
    vm.grayCapacity = GROW_CAPACITY(vm.grayCapacity);
    vm.grayStack = (Obj **)realloc(vm.grayStack, sizeof(Obj *) * (size_t)vm.grayCapacity);
    if (vm.grayStack == NULL)
      exit(1);
  }
  vm.grayStack[vm.grayCount++] = object;
}
static void markValue(Value value) {
  if (IS_OBJ(value))
    markObject(AS_OBJ(value));
}
static void markArray(ValueArray *array) {
  for (int i = 0; i < array->count; i++)
    markValue(array->values[i]);
}
static void markTable(Table *table) {
  for (int i = 0; i < table->capacity; i++) {
    Entry *entry = &table->entries[i];
    markObject((Obj *)entry->key);
    markValue(entry->value);
  }
}
static void blackenObject(Obj *object) {
  switch (object->type) {
  case OBJ_FUNCTION: {
    ObjFunction *function = (ObjFunction *)object;
    markObject((Obj *)function->name);
    markArray(&function->chunk.constants);
    break;
  }
  case OBJ_LIST:
    markArray(&((ObjList *)object)->items);
    break;
  case OBJ_STRING:
    break;
  }
}
static void freeObject(Obj *object) {
  switch (object->type) {
  case OBJ_FUNCTION: {
    ObjFunction *function = (ObjFunction *)object;
    freeChunk(&function->chunk);
    FREE(ObjFunction, object);
    break;
  }
  case OBJ_LIST: {
    ObjList *list = (ObjList *)object;
    freeValueArray(&list->items);
    FREE(ObjList, object);
    break;
  }
  case OBJ_STRING: {
    ObjString *string = (ObjString *)object;
    FREE_ARRAY(char, string->chars, string->length + 1);
    FREE(ObjString, object);
    break;
  }
  }
}
static void markRoots(void) {
  for (Value *slot = vm.stack; slot < vm.stackTop; slot++)
    markValue(*slot);
  markTable(&vm.globals);
}
static void traceReferences(void) {
  while (vm.grayCount > 0) {
    Obj *object = vm.grayStack[--vm.grayCount];
    blackenObject(object);
  }
}
static void tableRemoveWhite(Table *table) {
  for (int i = 0; i < table->capacity; i++) {
    Entry *entry = &table->entries[i];
    if (entry->key != NULL && !entry->key->obj.isMarked)
      tableDelete(table, entry->key);
  }
}
static void sweep(void) {
  Obj *previous = NULL;
  Obj *object = vm.objects;
  while (object != NULL) {
    if (object->isMarked) {
      object->isMarked = false;
      previous = object;
      object = object->next;
    } else {
      Obj *unreached = object;
      object = object->next;
      if (previous != NULL)
        previous->next = object;
      else
        vm.objects = object;
      freeObject(unreached);
    }
  }
}
static void collectGarbage(void) {
  markRoots();
  traceReferences();
  tableRemoveWhite(&vm.strings);
  sweep();
  vm.nextGC = vm.bytesAllocated * GC_HEAP_GROW_FACTOR;
}
static void freeObjects(void) {
  Obj *object = vm.objects;
  while (object != NULL) {
    Obj *next = object->next;
    freeObject(object);
    object = next;
  }
  free(vm.grayStack);
}

/* ---- running ---- */
static void resetStack(void) { vm.stackTop = vm.stack; }
static void initVM(void) {
  resetStack();
  vm.objects = NULL;
  vm.bytesAllocated = 0;
  vm.nextGC = 4096;
  vm.grayCount = 0;
  vm.grayCapacity = 0;
  vm.grayStack = NULL;
  initTable(&vm.globals);
  initTable(&vm.strings);
}
static void freeVM(void) {
  freeTable(&vm.globals);
  freeTable(&vm.strings);
  freeObjects();
}
static void printValue(Value value) {
  switch (value.type) {
  case VAL_BOOL: printf(AS_BOOL(value) ? "true" : "false"); break;
  case VAL_NIL: printf("nil"); break;
  case VAL_NUMBER: printf("%g", AS_NUMBER(value)); break;
  case VAL_OBJ:
    switch (OBJ_TYPE(value)) {
    case OBJ_STRING: printf("%s", AS_CSTRING(value)); break;
    case OBJ_FUNCTION: printf("<fn>"); break;
    case OBJ_LIST: {
      ObjList *list = AS_LIST(value);
      printf("[");
      for (int i = 0; i < list->items.count; i++) {
        if (i > 0) printf(", ");
        printValue(list->items.values[i]);
      }
      printf("]");
      break;
    }
    }
    break;
  }
}
static void concatenate(void) {
  ObjString *b = AS_STRING(peek(0));
  ObjString *a = AS_STRING(peek(1));
  int length = a->length + b->length;
  char *chars = ALLOCATE(char, length + 1);
  memcpy(chars, a->chars, (size_t)a->length);
  memcpy(chars + a->length, b->chars, (size_t)b->length);
  chars[length] = '\0';
  ObjString *result = takeString(chars, length);
  pop();
  pop();
  push(OBJ_VAL(result));
}

typedef enum { OP_CONSTANT, OP_ADD, OP_LESS, OP_SET, OP_GET, OP_APPEND, OP_JUMP_IF, OP_LOOP, OP_POP, OP_PRINT, OP_LIST, OP_RETURN } OpCode;
#define READ_BYTE() (*vm.ip++)
#define READ_CONSTANT() (vm.chunk->constants.values[READ_BYTE()])
static bool runtimeError(const char *format, ...) {
  va_list args;
  va_start(args, format);
  vfprintf(stderr, format, args);
  va_end(args);
  fputs("\n", stderr);
  size_t instruction = (size_t)(vm.ip - vm.chunk->code - 1);
  fprintf(stderr, "[line %d] in script\n", vm.chunk->lines[instruction]);
  resetStack();
  return false;
}
static bool run(void) {
  for (;;) {
    uint8_t instruction;
    switch (instruction = READ_BYTE()) {
    case OP_CONSTANT: push(READ_CONSTANT()); break;
    case OP_ADD:
      if (IS_STRING(peek(0)) && IS_STRING(peek(1))) {
        concatenate();
      } else if (IS_NUMBER(peek(0)) && IS_NUMBER(peek(1))) {
        double b = AS_NUMBER(pop());
        double a = AS_NUMBER(pop());
        push(NUMBER_VAL(a + b));
      } else {
        return runtimeError("Operands must be two numbers or two strings.");
      }
      break;
    case OP_LESS: {
      double b = AS_NUMBER(pop());
      double a = AS_NUMBER(pop());
      push(BOOL_VAL(a < b));
      break;
    }
    case OP_SET: {
      ObjString *name = AS_STRING(READ_CONSTANT());
      tableSet(&vm.globals, name, peek(0));
      pop();
      break;
    }
    case OP_GET: {
      ObjString *name = AS_STRING(READ_CONSTANT());
      Value value;
      if (!tableGet(&vm.globals, name, &value))
        return runtimeError("Undefined variable '%s'.", name->chars);
      push(value);
      break;
    }
    case OP_LIST: push(OBJ_VAL(newList())); break;
    case OP_APPEND: {
      ObjList *list = AS_LIST(peek(1));
      writeValueArray(&list->items, peek(0));
      pop();
      pop();
      break;
    }
    case OP_JUMP_IF: {
      uint8_t offset = READ_BYTE();
      Value v = pop();
      if (v.type == VAL_NIL || (v.type == VAL_BOOL && !AS_BOOL(v)))
        vm.ip += offset;
      break;
    }
    case OP_LOOP: {
      uint8_t offset = READ_BYTE();
      vm.ip -= offset;
      break;
    }
    case OP_POP: pop(); break;
    case OP_PRINT:
      printValue(pop());
      printf("\n");
      break;
    case OP_RETURN: return true;
    }
  }
}
static bool interpret(ObjFunction *function) {
  push(OBJ_VAL(function));
  vm.chunk = &function->chunk;
  vm.ip = vm.chunk->code;
  return run();
}

static uint8_t name(ObjFunction *f, const char *text) {
  return (uint8_t)addConstant(&f->chunk, OBJ_VAL(copyString(text, (int)strlen(text))));
}
static uint8_t number(ObjFunction *f, double n) {
  return (uint8_t)addConstant(&f->chunk, NUMBER_VAL(n));
}
static void emitBytes(ObjFunction *f, int line, int n, const uint8_t *bytes) {
  for (int i = 0; i < n; i++)
    writeChunk(&f->chunk, bytes[i], line);
}
#define EMIT(f, line, ...)                                                     \
  do {                                                                         \
    const uint8_t bytes_[] = {__VA_ARGS__};                                    \
    emitBytes(f, line, (int)sizeof bytes_, bytes_);                            \
  } while (0)

int main(void) {
  initVM();
  ObjFunction *f = newFunction();
  push(OBJ_VAL(f));
  uint8_t i = name(f, "i"), s = name(f, "s"), l = name(f, "l"), ab = name(f, "ab");
  uint8_t zero = number(f, 0), one = number(f, 1), limit = number(f, 60), bad = name(f, "missing");
  EMIT(f, 1, OP_CONSTANT, zero, OP_SET, i, OP_CONSTANT, ab, OP_SET, s, OP_LIST, OP_SET, l, OP_GET);
  EMIT(f, 2, i, OP_CONSTANT, limit, OP_LESS, OP_JUMP_IF, 21, OP_GET, l, OP_GET, i, OP_APPEND,
       OP_GET, s, OP_CONSTANT, ab, OP_ADD, OP_SET, s, OP_GET, i, OP_CONSTANT, one, OP_ADD, OP_SET, i, OP_LOOP);
  EMIT(f, 3, 28);
  EMIT(f, 4, OP_GET, s, OP_PRINT, OP_GET, l, OP_PRINT);
  EMIT(f, 5, OP_GET, bad, OP_PRINT, OP_RETURN);
  bool ok = interpret(f);
  printf("%s, %s\n", ok ? "done" : "failed", vm.bytesAllocated < 20000 ? "collected" : "grew");
  freeVM();
  return 0;
}
