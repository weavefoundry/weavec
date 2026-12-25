#ifndef VALUE_H
#define VALUE_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum { VAL_NIL, VAL_BOOL, VAL_NUMBER, VAL_STRING } ValueType;

typedef struct ObjString {
  struct ObjString *next; /* all strings, for freeing */
  size_t length;
  uint32_t hash;
  char *chars;
} ObjString;

typedef struct {
  ValueType type;
  union {
    bool boolean;
    double number;
    ObjString *string;
  } as;
} Value;

static inline Value nil_value(void) { return (Value){.type = VAL_NIL, .as = {.number = 0}}; }
static inline Value bool_value(bool b) { return (Value){.type = VAL_BOOL, .as = {.boolean = b}}; }
static inline Value number_value(double n) { return (Value){.type = VAL_NUMBER, .as = {.number = n}}; }
static inline Value string_value(ObjString *s) { return (Value){.type = VAL_STRING, .as = {.string = s}}; }

typedef struct {
  int capacity;
  int count;
  Value *values;
} ValueArray;

void value_array_init(ValueArray *array);
int value_array_add(ValueArray *array, Value value);
void value_array_free(ValueArray *array);
bool values_equal(Value a, Value b);
void print_value(Value value);
#endif
