#ifndef BUFFER_H
#define BUFFER_H

#include <stddef.h>
#include <stdint.h>

typedef struct buffer {
  uint8_t *data;
  size_t length;
  size_t capacity;
} buffer;

/* Reads a block of bytes from its start; the first bad read sticks. */
typedef struct reader {
  const uint8_t *data;
  size_t length;
  size_t pos;
  int bad;
} reader;

void buffer_init(buffer *b);
void buffer_free(buffer *b);
int buffer_write(buffer *b, const void *data, size_t n);
int buffer_u16(buffer *b, uint16_t v);
int buffer_u32(buffer *b, uint32_t v);

void reader_init(reader *r, const uint8_t *data, size_t length);
uint16_t reader_u16(reader *r);
uint32_t reader_u32(reader *r);
/* The next n bytes, or null. */
const uint8_t *reader_bytes(reader *r, size_t n);

#endif
