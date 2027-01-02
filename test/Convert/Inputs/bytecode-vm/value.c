#include "value.h"
#include "memory.h"
#include <stdio.h>
#include <string.h>

void value_array_init(ValueArray *array) {
  array->values = NULL;
  array->capacity = 0;
  array->count = 0;
}

int value_array_add(ValueArray *array, Value value) {
  if (array->capacity < array->count + 1) {
    int capacity = GROW_CAPACITY(array->capacity);
    array->values = xrealloc(array->values, sizeof(Value) * (size_t)capacity);
    array->capacity = capacity;
  }
  array->values[array->count] = value;
  return array->count++;
}

void value_array_free(ValueArray *array) {
  free(array->values);
  value_array_init(array);
}

bool values_equal(Value a, Value b) {
  if (a.type != b.type)
    return false;
  switch (a.type) {
  case VAL_NIL:
    return true;
  case VAL_BOOL:
    return a.as.boolean == b.as.boolean;
  case VAL_NUMBER:
    return a.as.number == b.as.number;
  case VAL_STRING:
    return a.as.string == b.as.string;
  }
  return false;
}

void print_value(Value value) {
  switch (value.type) {
  case VAL_NIL:
    printf("nil");
    break;
  case VAL_BOOL:
    printf(value.as.boolean ? "true" : "false");
    break;
  case VAL_NUMBER:
    printf("%g", value.as.number);
    break;
  case VAL_STRING:
    printf("%s", value.as.string->chars);
    break;
  }
}
