#ifndef TABLE_H
#define TABLE_H
#include "value.h"

typedef struct {
  ObjString *key;
  Value value;
} Entry;

typedef struct {
  int count;
  int capacity;
  Entry *entries;
} Table;

void table_init(Table *table);
void table_free(Table *table);
bool table_get(const Table *table, const ObjString *key, Value *value);
bool table_set(Table *table, ObjString *key, Value value);
bool table_delete(Table *table, const ObjString *key);
ObjString *table_find_string(const Table *table, const char *chars, size_t length, uint32_t hash);
#endif
