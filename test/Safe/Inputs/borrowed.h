#include <stddef.h>
#include <weavec.h>

typedef struct {
  const unsigned char *WEAVEC_BORROWED WEAVEC_COUNTED_BY(length) content;
  size_t length;
  size_t offset;
} parse_buffer;

const unsigned char *leak(parse_buffer *b);
