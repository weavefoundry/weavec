#include "table.h"
#include "memory.h"
#include <string.h>

#define TABLE_MAX_LOAD 0.75

void table_init(Table *table) {
  table->count = 0;
  table->capacity = 0;
  table->entries = NULL;
}

void table_free(Table *table) {
  free(table->entries);
  table_init(table);
}

static Entry *find_entry(Entry *entries, int capacity, const ObjString *key) {
  uint32_t index = key->hash % (uint32_t)capacity;
  Entry *tombstone = NULL;
  for (;;) {
    Entry *entry = &entries[index];
    if (entry->key == NULL) {
      if (entry->value.type == VAL_NIL)
        return tombstone != NULL ? tombstone : entry;
      if (tombstone == NULL)
        tombstone = entry;
    } else if (entry->key == key) {
      return entry;
    }
    index = (index + 1) % (uint32_t)capacity;
  }
}

static void adjust_capacity(Table *table, int capacity) {
  Entry *entries = xmalloc(sizeof(Entry) * (size_t)capacity);
  for (int i = 0; i < capacity; i++) {
    entries[i].key = NULL;
    entries[i].value = nil_value();
  }
  table->count = 0;
  for (int i = 0; i < table->capacity; i++) {
    Entry *entry = &table->entries[i];
    if (entry->key == NULL)
      continue;
    Entry *dest = find_entry(entries, capacity, entry->key);
    dest->key = entry->key;
    dest->value = entry->value;
    table->count++;
  }
  free(table->entries);
  table->entries = entries;
  table->capacity = capacity;
}

bool table_get(const Table *table, const ObjString *key, Value *value) {
  if (table->count == 0)
    return false;
  Entry *entry = find_entry(table->entries, table->capacity, key);
  if (entry->key == NULL)
    return false;
  *value = entry->value;
  return true;
}

bool table_set(Table *table, ObjString *key, Value value) {
  if (table->count + 1 > table->capacity * TABLE_MAX_LOAD)
    adjust_capacity(table, GROW_CAPACITY(table->capacity));
  Entry *entry = find_entry(table->entries, table->capacity, key);
  bool is_new = entry->key == NULL;
  if (is_new && entry->value.type == VAL_NIL)
    table->count++;
  entry->key = key;
  entry->value = value;
  return is_new;
}

bool table_delete(Table *table, const ObjString *key) {
  if (table->count == 0)
    return false;
  Entry *entry = find_entry(table->entries, table->capacity, key);
  if (entry->key == NULL)
    return false;
  entry->key = NULL;
  entry->value = bool_value(true);
  return true;
}

ObjString *table_find_string(const Table *table, const char *chars, size_t length, uint32_t hash) {
  if (table->count == 0)
    return NULL;
  uint32_t index = hash % (uint32_t)table->capacity;
  for (;;) {
    const Entry *entry = &table->entries[index];
    if (entry->key == NULL) {
      if (entry->value.type == VAL_NIL)
        return NULL;
    } else if (entry->key->length == length && entry->key->hash == hash &&
               memcmp(entry->key->chars, chars, length) == 0) {
      return entry->key;
    }
    index = (index + 1) % (uint32_t)table->capacity;
  }
}
