#include "codec.h"

#include <string.h>

static int store(buffer *out, const uint8_t *data, size_t length) {
  return buffer_write(out, data, length);
}

static int rle_pack(buffer *out, const uint8_t *data, size_t length) {
  size_t i = 0;
  while (i < length) {
    size_t run = 1;
    while (i + run < length && run < 255 && data[i + run] == data[i])
      run++;
    uint8_t pair[2] = {(uint8_t)run, data[i]};
    if (buffer_write(out, pair, 2) != 0)
      return -1;
    i += run;
  }
  return 0;
}

static int rle_unpack(buffer *out, const uint8_t *data, size_t length) {
  if (length % 2 != 0)
    return -1;
  for (const uint8_t *p = data, *end = data + length; p < end; p += 2) {
    uint8_t chunk[255];
    memset(chunk, p[1], p[0]);
    if (buffer_write(out, chunk, p[0]) != 0)
      return -1;
  }
  return 0;
}

#define HASH_SIZE 1024
#define MIN_MATCH 4
#define MAX_MATCH 130

static unsigned hash4(const uint8_t *p) {
  uint32_t v = (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
  return v * 2654435761u >> 22;
}

static int flush_literals(buffer *out, const uint8_t *start, const uint8_t *end) {
  while (start < end) {
    size_t n = (size_t)(end - start);
    if (n > 127)
      n = 127;
    uint8_t head = (uint8_t)n;
    if (buffer_write(out, &head, 1) != 0 || buffer_write(out, start, n) != 0)
      return -1;
    start += n;
  }
  return 0;
}

/* A byte below 128 begins that many literals; others a match with an offset. */
static int lz_pack(buffer *out, const uint8_t *data, size_t length) {
  size_t heads[HASH_SIZE];
  size_t i = 0, literal = 0;
  for (size_t h = 0; h < HASH_SIZE; h++)
    heads[h] = (size_t)-1;
  while (i + MIN_MATCH <= length) {
    unsigned h = hash4(data + i);
    size_t at = heads[h];
    heads[h] = i;
    if (at != (size_t)-1 && i - at <= 0xFFFF && memcmp(data + at, data + i, MIN_MATCH) == 0) {
      size_t n = MIN_MATCH;
      while (i + n < length && n < MAX_MATCH && data[at + n] == data[i + n])
        n++;
      if (flush_literals(out, data + literal, data + i) != 0)
        return -1;
      uint8_t head = (uint8_t)(0x80 | (n - MIN_MATCH));
      if (buffer_write(out, &head, 1) != 0 || buffer_u16(out, (uint16_t)(i - at)) != 0)
        return -1;
      i += n;
      literal = i;
    } else {
      i++;
    }
  }
  return flush_literals(out, data + literal, data + length);
}

static int lz_unpack(buffer *out, const uint8_t *data, size_t length) {
  reader r;
  reader_init(&r, data, length);
  while (r.pos < r.length) {
    const uint8_t *head = reader_bytes(&r, 1);
    if (*head < 0x80) {
      const uint8_t *literals = reader_bytes(&r, *head);
      if (!literals || buffer_write(out, literals, *head) != 0)
        return -1;
      continue;
    }
    size_t n = (size_t)(*head & 0x7F) + MIN_MATCH;
    size_t offset = reader_u16(&r);
    if (r.bad || offset == 0 || offset > out->length)
      return -1;
    while (n-- > 0) {
      uint8_t byte = out->data[out->length - offset];
      if (buffer_write(out, &byte, 1) != 0)
        return -1;
    }
  }
  return 0;
}

static const codec codecs[] = {
    {METHOD_STORE, "store", store, store},
    {METHOD_RLE, "rle", rle_pack, rle_unpack},
    {METHOD_LZ, "lz", lz_pack, lz_unpack},
};

const codec *codec_find(uint16_t method) {
  for (size_t i = 0; i < sizeof(codecs) / sizeof(*codecs); i++)
    if (codecs[i].method == method)
      return &codecs[i];
  return NULL;
}

const codec *codec_pack_best(buffer *out, const uint8_t *data, size_t length) {
  const codec *best = NULL;
  buffer smallest;
  buffer_init(&smallest);
  for (size_t i = 0; i < sizeof(codecs) / sizeof(*codecs); i++) {
    buffer attempt;
    buffer_init(&attempt);
    if (codecs[i].pack(&attempt, data, length) != 0) {
      buffer_free(&attempt);
      buffer_free(&smallest);
      return NULL;
    }
    if (best == NULL || attempt.length < smallest.length) {
      buffer_free(&smallest);
      smallest = attempt;
      best = &codecs[i];
    } else {
      buffer_free(&attempt);
    }
  }
  buffer_free(out);
  *out = smallest;
  return best;
}
