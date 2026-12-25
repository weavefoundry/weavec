#include "buffer.h"

#include <stdlib.h>
#include <string.h>

void buffer_init(buffer *b) { memset(b, 0, sizeof(*b)); }

void buffer_free(buffer *b) {
  free(b->data);
  buffer_init(b);
}

int buffer_write(buffer *b, const void *data, size_t n) {
  if (b->length + n > b->capacity) {
    size_t capacity = b->capacity ? b->capacity : 64;
    while (capacity < b->length + n)
      capacity *= 2;
    uint8_t *grown = realloc(b->data, capacity);
    if (grown == NULL)
      return -1;
    b->data = grown;
    b->capacity = capacity;
  }
  if (n > 0)
    memcpy(b->data + b->length, data, n);
  b->length += n;
  return 0;
}

int buffer_u16(buffer *b, uint16_t v) {
  uint8_t bytes[2] = {(uint8_t)v, (uint8_t)(v >> 8)};
  return buffer_write(b, bytes, sizeof(bytes));
}

int buffer_u32(buffer *b, uint32_t v) {
  uint8_t bytes[4];
  for (int i = 0; i < 4; i++)
    bytes[i] = (uint8_t)(v >> (8 * i));
  return buffer_write(b, bytes, sizeof(bytes));
}

void reader_init(reader *r, const uint8_t *data, size_t length) {
  r->data = data;
  r->length = length;
  r->pos = 0;
  r->bad = 0;
}

const uint8_t *reader_bytes(reader *r, size_t n) {
  if (r->bad || n > r->length - r->pos) {
    r->bad = 1;
    return NULL;
  }
  const uint8_t *p = r->data + r->pos;
  r->pos += n;
  return p;
}

uint16_t reader_u16(reader *r) {
  const uint8_t *p = reader_bytes(r, 2);
  return p ? (uint16_t)(p[0] | p[1] << 8) : 0;
}

uint32_t reader_u32(reader *r) {
  const uint8_t *p = reader_bytes(r, 4);
  uint32_t v = 0;
  if (!p)
    return 0;
  for (int i = 3; i >= 0; i--)
    v = v << 8 | p[i];
  return v;
}
