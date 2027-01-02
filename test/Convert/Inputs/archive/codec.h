#ifndef CODEC_H
#define CODEC_H

#include <stdint.h>

#include "buffer.h"

enum { METHOD_STORE = 0, METHOD_RLE = 1, METHOD_LZ = 2 };

typedef struct codec {
  uint16_t method;
  const char *name;
  int (*pack)(buffer *out, const uint8_t *data, size_t length);
  int (*unpack)(buffer *out, const uint8_t *data, size_t length);
} codec;

const codec *codec_find(uint16_t method);
/* Packs with the codec that makes the smallest result. */
const codec *codec_pack_best(buffer *out, const uint8_t *data, size_t length);

#endif
