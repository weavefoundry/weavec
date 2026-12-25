#ifndef FORMAT_H
#define FORMAT_H

/* What the writer and the reader share: the file is a magic, the packed
   members, the directory, and the directory's offset and count. */

#include <stddef.h>
#include <stdint.h>

#define ARCHIVE_MAGIC "WAR1"
#define ARCHIVE_TAIL 8

typedef struct entry {
  char *name;
  uint16_t method;
  uint32_t size;
  uint32_t packed;
  uint32_t crc;
  uint32_t offset;
} entry;

void entries_free(entry *entries, size_t count);

#endif
