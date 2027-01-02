#include "chunk.h"
#include "memory.h"

void chunk_init(Chunk *chunk) {
  chunk->count = 0;
  chunk->capacity = 0;
  chunk->code = NULL;
  chunk->lines = NULL;
  value_array_init(&chunk->constants);
}

void chunk_write(Chunk *chunk, uint8_t byte, int line) {
  if (chunk->capacity < chunk->count + 1) {
    chunk->capacity = GROW_CAPACITY(chunk->capacity);
    chunk->code = xrealloc(chunk->code, (size_t)chunk->capacity);
    chunk->lines = xrealloc(chunk->lines, sizeof(int) * (size_t)chunk->capacity);
  }
  chunk->code[chunk->count] = byte;
  chunk->lines[chunk->count] = line;
  chunk->count++;
}

int chunk_add_constant(Chunk *chunk, Value value) {
  return value_array_add(&chunk->constants, value);
}

void chunk_free(Chunk *chunk) {
  free(chunk->code);
  free(chunk->lines);
  value_array_free(&chunk->constants);
  chunk_init(chunk);
}
